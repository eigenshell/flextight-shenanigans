/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho on the Pico (the Pico port, Parts C-F): what ftwebd's main
 * puts together, on the server firmware. The task queue (its executor
 * on core 1), the ledger, the focus map, the events and the data ring,
 * Sancho's API (sc_api) behind the HTTPS server (sc_pico_server), the
 * scanner's own records in the store (focus.txt, dmax.txt, the focus
 * map), the microcode's route, the pump; on port 80 of the station a
 * redirect to https, and sancho.local by mDNS. */
#ifndef SC_PICO_SANCHO_H
#define SC_PICO_SANCHO_H

#include <stdbool.h>
#include <stdint.h>

/* Once at boot, after the log, USB and Wi-Fi: everything above
 * started (core 1 too). Said in the log what did not start. */
void sc_pico_sancho_setup(void);

/* Every turn of core 0's loop: the server, the API's watchdog, the
 * pump, the station's address (the certificate, mDNS), the status log.
 * true: something wants the next turn soon. */
bool sc_pico_sancho_poll(void);

#endif
