/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's server firmware for the Pico 2 W on a BlueSCSI v2 Desktop
 * board (the Pico port, Parts C-F): the whole of Sancho standalone.
 * Wi-Fi (the setup AP and its portal, the station), HTTPS with the page
 * inside the image, Sancho's API and its task queue, the scanner over
 * the board's own initiator. No USB host, no bridge: the USB port is a
 * serial port that prints the log (read it with any terminal at any
 * speed: `cat /dev/ttyACM0`).
 *
 * Core 0 (here): one loop, never waiting on anything but the next
 * event: USB, the radio and lwIP, the HTTPS server and the API, the
 * watchdog. Core 1: the queue's executor, all SCSI
 * (sc_pico_runtime.h). */
#include <hardware/watchdog.h>
#include <pico/cyw43_arch.h>
#include <pico/time.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_log.h"
#include "sc_pico_runtime.h"
#include "sc_pico_sancho.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"
#include "tusb.h"

/* A main loop stuck this long reboots the board. The RP2350's watchdog
 * counts at most ~16.7 s; a TLS handshake takes well under a second. */
#define WATCHDOG_MS 15000
/* the loop's longest sleep while something is under way (a stream's
 * timers, a reply waiting for room), and while all is idle (lwIP's own
 * timers wake it anyway) */
#define BUSY_SLEEP_MS 5
#define IDLE_SLEEP_MS 50
/* the log copied to USB this many bytes at most per turn */
#define LOG_CHUNK 256

/* the log ring, out of the USB serial port while a terminal holds it
 * open (DTR); else it keeps the last 8 KiB */
static void send_log(void) {
  uint8_t chunk[LOG_CHUNK];
  if(tud_cdc_connected() == false) return;
  uint32_t room = tud_cdc_write_available();
  if(room == 0) return;
  if(room > sizeof chunk) room = sizeof chunk;
  uint32_t length = sc_pico_log_read(chunk, room);
  if(length == 0) return;
  tud_cdc_write(chunk, length);
  tud_cdc_write_flush();
}

static void run(void) {
  /* USB first: the radio's start holds up enumeration a little; hosts
   * wait seconds */
  tusb_init();
  sc_pico_wifi_setup();
  sc_pico_sancho_setup();
  for(;;) {
    watchdog_update();
    tud_task();
    send_log();
    sc_pico_wifi_poll_network();
    sc_pico_wifi_poll();
    bool is_busy = sc_pico_sancho_poll();
    if(sc_pico_runtime_take_wake() || tud_task_event_ready()) continue;
    /* the radio, lwIP's timers, core 1's wake (sev) end the sleep early */
    uint32_t sleep_ms = is_busy ? BUSY_SLEEP_MS : IDLE_SLEEP_MS;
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
  watchdog_enable(WATCHDOG_MS, true);
  sc_pico_run_on_core0_stack(run);
}
