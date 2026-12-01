/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_MICROCODE_H
#define SC_PICO_MICROCODE_H

/* Once at boot, after the bridge and Wi-Fi: starts io_scsi_pico on the
 * bridge's bus, reads the scanner section (logged) and serves the
 * station's site when Wi-Fi runs. */
void sc_pico_microcode_setup(void);

/* Every pass of the main loop, never from inside a command: stores a
 * POST's file and answers it, probes the scanner when due and no USB
 * host has the port open, and uploads the stored image to the loader. A
 * probe takes up to ~1.75 s (250 ms per silent SCSI ID), an upload some
 * seconds (up to ~90 s when the scanner stalls); USB and Wi-Fi are
 * served meanwhile. */
void sc_pico_microcode_poll(void);

#endif
