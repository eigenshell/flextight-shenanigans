/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The microcode step on the Pico (setup spec Part C, plan S2, S4): the
 * scanner section of the data partition, the station's HTTP site (GET
 * /, GET and POST /setup/microcode, sc_microcode's) and, while no USB
 * host has the port open, the scanner probes and the upload of the
 * stored image to the loader (libsancho's sc_find_and_open_scanner and
 * sc_upload_microcode over io_scsi_pico). The rules are sc_microcode's;
 * this file wires them to the board: the flash, the bridge's one 64 KiB
 * buffer, the HTTP server and the log.
 *
 * A POST's 65536 bytes stream into the bridge's buffer (lent while no
 * USB host has the port open: 409 otherwise); the main loop then checks
 * and stores them and answers, never an lwIP callback. The upload reads
 * the stored image into the same buffer and holds it until done; USB
 * requests wait meanwhile. Cadence: sc_microcode.h (a probe every 10 s,
 * a failed upload retried after 60 s, three times per power-up). */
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
