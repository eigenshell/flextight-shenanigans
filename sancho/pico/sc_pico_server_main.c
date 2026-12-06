/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/watchdog.h>
#include <pico/binary_info.h>
#include <pico/bootrom.h>
#include <pico/cyw43_arch.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_log.h"
#include "sc_pico_runtime.h"
#include "sc_pico_sancho.h"
#include "sc_pico_usb_net.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"
#include "tusb.h"

#define STUCK_MAIN_LOOP_REBOOT_MS 15000
#define RP2350_WATCHDOG_MAX_MS 16777
_Static_assert(STUCK_MAIN_LOOP_REBOOT_MS <= RP2350_WATCHDOG_MAX_MS,
               "the RP2350's watchdog counts at most 16777 ms");
#define LOOP_MAX_SLEEP_WHILE_BUSY_MS 5
#define LOOP_MAX_SLEEP_WHILE_IDLE_MS 50
#define LOG_BYTES_PER_TURN_MAX 256
#define BOOTSEL_TOUCH_BAUD 1200
#define BOOTSEL_ACTIVITY_LED_OFF 0
#define BOOTSEL_ALL_INTERFACES_ON 0

bi_decl(bi_program_version_string(SC_STAMP));

static volatile bool is_bootsel_touched;

static void do_nothing_the_wake_alone_ends_the_radio_wait(
  async_context_t* context, async_when_pending_worker_t* worker) {
  (void)context;
  (void)worker;
}

static async_when_pending_worker_t usb_event_ends_the_radio_wait = {
  .do_work = do_nothing_the_wake_alone_ends_the_radio_wait,
};

void tud_event_hook_cb(uint8_t rhport, uint32_t event_id, bool in_isr) {
  (void)rhport;
  (void)event_id;
  (void)in_isr;
  if(sc_pico_wifi_is_on()) {
    async_context_set_work_pending(cyw43_arch_async_context(),
                                   &usb_event_ends_the_radio_wait);
  } else {
    sc_pico_runtime_wake(NULL);
  }
}

static void wake_on_usb_events_while_the_radio_sleeps_the_loop(void) {
  if(sc_pico_wifi_is_on() == false) return;
  async_context_add_when_pending_worker(cyw43_arch_async_context(),
                                        &usb_event_ends_the_radio_wait);
}

void tud_cdc_line_coding_cb(uint8_t interface,
                            const cdc_line_coding_t* coding) {
  (void)interface;
  if(coding->bit_rate == BOOTSEL_TOUCH_BAUD) is_bootsel_touched = true;
}

static void reboot_to_bootsel_when_touched_at_1200_baud(void) {
  if(is_bootsel_touched == false) return;
  sc_pico_log("usb: 1200-baud touch, rebooting into the USB bootloader");
  reset_usb_boot(BOOTSEL_ACTIVITY_LED_OFF, BOOTSEL_ALL_INTERFACES_ON);
}

static void send_log_while_terminal_open(void) {
  uint8_t chunk[LOG_BYTES_PER_TURN_MAX];
  if(tud_cdc_connected() == false) return;
  uint32_t room = tud_cdc_write_available();
  if(room == 0) return;
  if(room > sizeof chunk) room = sizeof chunk;
  uint32_t length = sc_pico_log_read(chunk, room);
  if(length == 0) return;
  tud_cdc_write(chunk, length);
  tud_cdc_write_flush();
}

static void start_usb_before_the_radio_whose_start_holds_up_enumeration(void) {
  tusb_init();
}

static void run(void) {
  start_usb_before_the_radio_whose_start_holds_up_enumeration();
  sc_pico_wifi_setup();
  wake_on_usb_events_while_the_radio_sleeps_the_loop();
  sc_pico_sancho_setup();
  for(;;) {
    watchdog_update();
    tud_task();
    sc_pico_usb_net_poll(sc_pico_wifi_is_on());
    reboot_to_bootsel_when_touched_at_1200_baud();
    send_log_while_terminal_open();
    sc_pico_wifi_poll_network();
    sc_pico_wifi_poll_outside_commands();
    bool is_busy = sc_pico_sancho_poll_is_busy();
    if(sc_pico_runtime_take_wake() ||
       tud_task_event_ready() ||
       sc_pico_usb_net_is_frame_left_for_the_next_poll()) {
      continue;
    }
    uint32_t sleep_ms =
      is_busy ? LOOP_MAX_SLEEP_WHILE_BUSY_MS : LOOP_MAX_SLEEP_WHILE_IDLE_MS;
    if(sc_pico_wifi_is_on()) {
      cyw43_arch_wait_for_work_until(make_timeout_time_ms(sleep_ms));
    } else {
      best_effort_wfe_or_timeout(make_timeout_time_ms(sleep_ms));
    }
  }
}

int main(void) {
  sc_pico_log_init();
  sc_pico_log("boot: %s (server)", SC_STAMP);
  if(watchdog_enable_caused_reboot())
    sc_pico_log("boot: the watchdog rebooted the board (a stuck loop)");
  watchdog_enable(STUCK_MAIN_LOOP_REBOOT_MS, true);
  sc_pico_run_on_core0_stack(run);
}
