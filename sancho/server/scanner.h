/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_SCANNER_H
#define FTWEBD_SCANNER_H

/* ftwebd owns the scanner (it never spawns ft): it finds and opens it at
 * start-up and, after a power-up, uploads its microcode as ft did
 * (cli_auto_upload: MICROCOD.3XX from --microcode, else beside ftwebd,
 * else the current directory; the first scan after it holds the cold
 * lamp's 35 s). The queue scans and parks through scanner_for_queue's
 * functions, which open the scanner again (and upload) when it was
 * absent or a scan or park failed, so a scanner switched on late or
 * power-cycled comes back without a restart. Not thread-safe: start-up
 * (before sc_queue_start), then the executor alone, then the stop
 * (after sc_queue_stop's join). */

#include <stdint.h>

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

/* The functions sc_queue_config.scanner takes. */
sc_queue_scanner scanner_for_queue(void);

/* Closes the scanner (nothing when none is open). */
void scanner_close(void);

#endif
