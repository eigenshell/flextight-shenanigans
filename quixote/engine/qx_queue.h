/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_queue: the review's queue, decided from the page's facts (review.js
 * keeps the network, the timers, the files and the screen). Each call
 * takes one JSON text and gives one back:
 *
 *  - "table": every frame's state, the frames to queue, the numbers
 *    started, the queue said and each decision's outcome per frame (the
 *    page reads them synchronously until its facts change);
 *  - "step": a queue snapshot reconciled with the page's tasks, as an
 *    ordered list of what the page does;
 *  - "recover": what ended while the page was away, and the frames left;
 *  - "ledger", "winFiles", "spoolSweep", "undoTrim", "undoRefusal",
 *    "nearest": the smaller rules of review.js of those names.
 *
 * The facts (frames, dec, landed, rescan, scanning, failed, tasks) and
 * each call's own keys are written down in qx_queue.c, above each call.
 * Values are read as the page's JS would read them: === and includes on
 * numbers and strings, a missing key as undefined. */
#ifndef QX_QUEUE_H
#define QX_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* the undo stacks' caps: entries, and their job texts' length (each
 * entry counted 48 more) while more than one is left */
#define QX_QUEUE_UNDO_MAX 50
#define QX_QUEUE_UNDO_BYTES (192 * 1024)

/* call (one of the names above) on text (length bytes of JSON) -> a new
 * JSON text (malloc'd: free it), or NULL with error saying why (an
 * unknown call, input that is not JSON, memory ran out). */
char* qx_queue(const char* call, const char* text, size_t length,
               ft_err* error);

/* A scan label's 32-bit FNV-1a hash over length bytes (its UTF-8), as
 * Sancho's ledger keeps it (sancho/core/sc_ledger.c sc_ledger_hash_label). */
uint32_t qx_queue_hash_label(const char* label, size_t length);

#endif
