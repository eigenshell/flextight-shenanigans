/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_BODY_H
#define FTWEBD_BODY_H

/* The JSON ftwebd reads and writes (spec section 3 and 8): a task as the
 * page posts it, the page's answer to a waiting task, a ledger line's
 * stats; the queue's snapshot and the session out. Strict and small:
 * objects, arrays of integers, strings of printable ASCII (escapes \"
 * and \\ only), integers (no fraction, no exponent); no true, false or
 * null in. Unknown and repeated keys are refused. No heap, no globals:
 * any thread may call it. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_ledger.h"
#include "sc_queue.h"

/* a refusal's text, NUL included */
#define BODY_REASON_MAX 160
/* an archive task's refusal: Sancho writes no scan file, the page's DNG
 * writer is not built yet (one-scan-path spec) */
#define BODY_NO_ARCHIVE \
  "archive scans need the page's DNG writer (one-scan-path); not yet"
/* a frame number's largest value (strip.review's 9999) */
#define BODY_FRAME_MAX 9999
/* the snapshot's text at its longest: per task its fields escaped (six
 * bytes a character at worst) and its keys, and the head */
#define BODY_TASK_JSON_MAX \
  (6 * (2 * SC_TASK_NAME_MAX + SC_TASK_FRAMES_MAX + SC_REASON_MAX) + 256)
#define BODY_SNAPSHOT_MAX (SC_QUEUE_SLOTS * BODY_TASK_JSON_MAX + 256)

/* A posted task (POST /api/tasks) into task: every field, and task->body
 * the task written again canonically (body_write_task), one line. The
 * names, the window's safety and the rest are sc_queue_add's.
 * text, length  the request body
 * task          receives the task (zeroed first)
 * reason        why it was refused
 * Returns 0, or -1 (reason says why). */
int32_t body_parse_task(const char* text, size_t length, sc_task* task,
                        char reason[BODY_REASON_MAX]);

/* The page's answer to a waiting task (PUT /api/tasks/{id}/focus):
 * {"offset":N} or {"sweep":[N,..]}. 0, or -1 (reason says why). */
int32_t body_parse_focus(const char* text, size_t length, sc_focus* answer,
                         char reason[BODY_REASON_MAX]);

/* A ledger line's stats (PUT /api/ledger/{id}): {"stats":"..."}. The
 * text itself is sc_ledger_add_stats's to check. 0, or -1. */
int32_t body_parse_stats(const char* text, size_t length,
                         char stats[SC_LEDGER_STATS_MAX],
                         char reason[BODY_REASON_MAX]);

/* task as one line of JSON, keys in a fixed order (what strip.resume
 * keeps). Returns the length, or -1 when it does not fit capacity. */
int32_t body_write_task(const sc_task* task, char* out, size_t capacity);

/* The queue's snapshot:
 * {"rev":R,"boot":B,"is_park_failed":b,"is_ledger_failed":
 * b,"detached":b,"tasks":[{"id","strip","kind","name","frames":[..],
 * "state","reason","crops"}]} with frames as the page sent them (an
 * array).
 * Returns the length, or -1 when it does not fit capacity. */
int32_t body_write_snapshot(uint64_t revision, uint32_t boot,
                            const sc_task_status* tasks, uint32_t count,
                            const sc_queue_status* status, char* out,
                            size_t capacity);

/* The session: {"rev":R,"boot":B,"has_controller":b,"epoch":E}. Returns
 * the length, or -1 when it does not fit capacity. */
int32_t body_write_session(uint64_t revision, uint32_t boot,
                           bool has_controller, uint32_t epoch, char* out,
                           size_t capacity);

/* text as a JSON string with its quotes ('"', '\\' and control
 * characters escaped). Returns the length, or -1 when it does not fit
 * capacity. */
int32_t body_write_string(const char* text, char* out, size_t capacity);

#endif
