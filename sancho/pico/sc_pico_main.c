/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's own firmware for the Pico 2 W on a BlueSCSI v2 Desktop
 * board: the USB bridge (the host's SCSI commands on the scanner's
 * bus), the Wi-Fi setup (AP, portal, station) and the microcode step
 * (the stored MICROCOD.3XX to the scanner's loader, its page on the
 * station). One core, one loop,
 * no RTOS: USB, lwIP and the CYW43 driver are all polled from here.
 * Core 1 is never started (it waits in the boot ROM), so flash writes
 * only have to stop core 0's interrupts (sc_pico_flash.c). */
#include <hardware/watchdog.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_pico_bridge.h"
#include "sc_pico_log.h"
#include "sc_pico_microcode.h"
#include "sc_pico_wifi.h"
#include "sc_version.h"
#include "tusb.h"

/* A main loop stuck this long reboots the board, so a wedged bus or
 * driver never needs the BOOTSEL button. Every wait in the firmware
 * feeds it (sc_pico_bridge_serve_background, also the initiator's idle
 * hook). Longer than the initiator's 10 s clock-out of a stuck target;
 * the RP2350's watchdog counts at most ~16.7 s. */
#define WATCHDOG_MS 15000

int main(void) {
  sc_pico_log_init();
  /* the version and build the update compares with a manifest's; the
   * text is also what tools/release/release.py looks for in the image */
  sc_pico_log("boot: %s", SC_STAMP);
  if(watchdog_enable_caused_reboot())
    sc_pico_log("boot: the watchdog rebooted the board (a stuck loop)");
  watchdog_enable(WATCHDOG_MS, true);
  /* USB first. The radio's start (its firmware load, well under a
   * second) holds up enumeration a little; hosts wait seconds. */
  tusb_init();
  sc_pico_bridge_setup();
  sc_pico_wifi_setup();
  sc_pico_microcode_setup();
  for(;;) {
    watchdog_update();
    tud_task();
    sc_pico_wifi_poll_network();
    sc_pico_bridge_poll();
    sc_pico_wifi_poll();
    sc_pico_microcode_poll();
  }
}
