/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_SCANNER_H
#define FTWEBD_SCANNER_H

/* ftwebd owns the scanner (it never spawns ft): it finds and opens it at
 * start-up and, after a power-up, uploads its microcode: the image
 * stored in the state folder (microcode.h) first, else as ft did
 * (cli_auto_upload: MICROCOD.3XX from --microcode, else beside ftwebd,
 * else the current directory); the first scan after it holds the cold
 * lamp's 35 s. The queue scans and parks through scanner_for_queue's
 * functions, which open the scanner again (and upload) when it was
 * absent or a scan or park failed, so a scanner switched on late or
 * power-cycled comes back without a restart. Each open tells
 * microcode.h what answered, and each upload how it went.
 *
 * One lock: every function here (and each of scanner_for_queue's) holds
 * it while it runs, so the executor's scans, a POST's upload
 * (scanner_bring_up, on its own thread) and the stop never meet on the
 * scanner. A scan holds it for the whole scan. */

#include <stdint.h>

#include "microcode.h"
#include "sancho.h"
#include "sc_queue.h"

/* the least hold of the first scan: ft's default (a warm lamp) */
#define SCANNER_FIRST_HOLD_MS 10000
/* after a microcode upload the lamp is cold (ft's FIRST_HOLD_COLD) */
#define SCANNER_COLD_HOLD_MS 35000

typedef struct scanner_config {
  /* --microcode; NULL: beside ftwebd, then the current directory */
  const char* microcode;
  /* what the scanner says */
  sc_message_function* message;
} scanner_config;

/* Keeps config (its strings must outlive ftwebd's run). */
void scanner_init(const scanner_config* config);

/* Finds and opens the scanner; a loader gets its microcode. 0: the
 * microcode answers; -1: no scanner, or the upload failed (said why;
 * the queue's functions try again). */
int32_t scanner_open(void);

/* The first scan's least hold: SCANNER_COLD_HOLD_MS after scanner_open
 * uploaded the microcode, else SCANNER_FIRST_HOLD_MS. */
uint32_t scanner_first_hold_ms(void);

/* A new image was stored (POST /setup/microcode): unless the scanner is
 * open and its microcode answered, opens it again, and a loader gets the
 * stored image. Waits for a running scan to end first. 0: the microcode
 * answers; -1: it does not, reason says why in a few words (no scanner,
 * the upload failed, no answer after it). microcode.h's
 * microcode_bring_up_function. */
int32_t scanner_bring_up(char reason[MICROCODE_ERROR_MAX]);

/* The functions sc_queue_config.scanner takes. */
sc_queue_scanner scanner_for_queue(void);

/* Closes the scanner (nothing when none is open). */
void scanner_close(void);

#endif
