/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's Wi-Fi on the Pico 2 W (setup spec Part A, plan S2, S3, S5):
 * the CYW43439 in AP+STA, the setup AP with its portal (sc_setup) and,
 * once a network is saved, the station that joins it at every boot.
 * Runs on the firmware's main loop next to the USB bridge: lwIP is
 * polled by cyw43_arch_poll(), this module's own work by
 * sc_pico_wifi_poll(). A long SCSI command keeps the main loop busy,
 * so the radio's requests wait until it ends (lwIP itself still runs
 * while the target holds BSY: the bridge polls it). */
#ifndef SC_PICO_WIFI_H
#define SC_PICO_WIFI_H

#include <stdbool.h>

/* Once at boot, after the log: starts the CYW43 and lwIP
 * (cyw43_arch_init), reads the config record and starts the station (a
 * saved network) or the setup AP (none). Logs the AP's SSID, password,
 * QR string and MAC. When the CYW43 does not start, Wi-Fi stays off
 * (logged) and every other call returns at once. */
void sc_pico_wifi_setup(void);

/* lwIP and the CYW43 driver (cyw43_arch_poll): received frames, their
 * timers and the setup AP's servers. Every pass of the main loop, and
 * from inside a long SCSI command or a reply that waits for USB. Does
 * nothing while Wi-Fi is off. */
void sc_pico_wifi_poll_network(void);

/* Every pass of the main loop, never from inside a command: the radio
 * work sc_setup asked for, the join's progress, the setup AP's timers,
 * the network-reset button. */
void sc_pico_wifi_poll(void);

/* true when the CYW43 and lwIP run (after sc_pico_wifi_setup): only
 * then may the station's servers start */
bool sc_pico_wifi_is_on(void);

struct netif;

/* The station's interface while it is joined and has its address;
 * NULL else. */
struct netif* sc_pico_wifi_station(void);

#endif
