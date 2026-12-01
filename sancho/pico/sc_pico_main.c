/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/watchdog.h>
#include <pico/binary_info.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_bridge.h"
#include "sc_pico_log.h"
#include "sc_pico_microcode.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"
#include "tusb.h"

#define STUCK_MAIN_LOOP_REBOOT_MS 15000
#define RP2350_WATCHDOG_MAX_MS 16777
_Static_assert(STUCK_MAIN_LOOP_REBOOT_MS <= RP2350_WATCHDOG_MAX_MS,
               "the RP2350's watchdog counts at most 16777 ms");

bi_decl(bi_program_version_string(SC_STAMP));

static void start_usb_before_the_radio_whose_start_holds_up_enumeration(void) {
  tusb_init();
}

int main(void) {
  sc_pico_log_init();
  sc_pico_log("boot: %s", SC_STAMP);
  if(watchdog_enable_caused_reboot())
    sc_pico_log("boot: the watchdog rebooted the board (a stuck loop)");
  watchdog_enable(STUCK_MAIN_LOOP_REBOOT_MS, true);
  start_usb_before_the_radio_whose_start_holds_up_enumeration();
  sc_pico_bridge_setup_as_initiator();
  sc_pico_wifi_setup();
  sc_pico_microcode_setup_after_the_bridge_and_wifi();
  for(;;) {
    watchdog_update();
    tud_task();
    sc_pico_wifi_poll_network();
    sc_pico_bridge_serve_next_request();
    sc_pico_wifi_poll_outside_commands();
    sc_pico_microcode_poll_from_the_main_loop_never_a_command();
  }
}
