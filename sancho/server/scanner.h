/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_SCANNER_H
#define FTWEBD_SCANNER_H

/* One lock: every function here (and each of scanner_for_queue's) holds
 * it while it runs, so the executor's scans, a POST's upload
 * (scanner_bring_up, on its own thread) and the stop never meet on the
 * scanner. A scan holds it for the whole scan. */

#include <stdint.h>

#include "microcode.h"
#include "sancho.h"
#include "sc_queue.h"

#define SCANNER_WARM_LAMP_FIRST_HOLD_MS 10000
#define SCANNER_COLD_LAMP_HOLD_MS 35000

typedef struct scanner_config {
  const char* microcode_path_or_null;
  sc_message_function* message;
} scanner_config;

void scanner_init(const scanner_config* config_outliving_the_run);

int32_t scanner_open(void);

uint32_t scanner_first_hold_ms(void);

int32_t scanner_bring_up(char reason[MICROCODE_ERROR_CAPACITY_BYTES]);

sc_queue_scanner scanner_for_queue(void);

void scanner_close(void);

#endif
