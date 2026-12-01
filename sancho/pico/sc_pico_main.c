/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <hardware/watchdog.h>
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

int main(void) {
  sc_pico_log_init();
  /* the version and build the update compares with a manifest's; the
   * text is also what tools/release/release.py looks for in the image */
  sc_pico_log("boot: %s", SC_STAMP);
  if(watchdog_enable_caused_reboot())
    sc_pico_log("boot: the watchdog rebooted the board (a stuck loop)");
  watchdog_enable(STUCK_MAIN_LOOP_REBOOT_MS, true);
  /* USB first. The radio's start (its firmware load, well under a
   * second) holds up enumeration a little; hosts wait seconds. */
  tusb_init();
  sc_pico_bridge_setup_as_initiator();
  sc_pico_wifi_setup();
  sc_pico_microcode_setup();
  for(;;) {
    watchdog_update();
    tud_task();
    sc_pico_wifi_poll_network();
    sc_pico_bridge_serve_next_request();
    sc_pico_wifi_poll_outside_commands();
    sc_pico_microcode_poll();
  }
}
