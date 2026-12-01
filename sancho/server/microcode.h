/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_MICROCODE_H
#define FTWEBD_MICROCODE_H

/* Locks: microcode's own is a leaf (nothing is called while it is held);
 * scanner.c calls in here with its scanner lock held, never the other
 * way. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_microcode.h"
#include "http.h"
#include "sc_events.h"
#include "sc_queue.h"

#define MICROCODE_ERROR_CAPACITY_BYTES 200

typedef enum {
  MICROCODE_SCANNER_NONE,
  MICROCODE_SCANNER_LOADER,
  MICROCODE_SCANNER_RUNNING
} microcode_scanner;

typedef enum {
  MICROCODE_IDLE,
  MICROCODE_UPLOADING,
  MICROCODE_FAILED
} microcode_upload;

typedef int32_t microcode_bring_up_function(
  char reason[MICROCODE_ERROR_CAPACITY_BYTES]);

int32_t microcode_init(const char* state_dir,
                       microcode_bring_up_function* bring_up_on_executor,
                       sc_queue* queue, sc_events* events_told_of_each_change);

bool microcode_copy_stored(uint8_t image[FT_MICROCODE_BYTES]);

void microcode_note_scanner(microcode_scanner seen_at_open);

void microcode_note_upload(microcode_upload state,
                           const char* error_when_failed_or_null);

void microcode_get(sc_api_reply* reply);

void microcode_post(sc_api_reply* reply, const char* body, size_t length_bytes,
                    bool has_job_read_before_the_call);

#endif
