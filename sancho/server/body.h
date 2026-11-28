/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_BODY_H
#define FTWEBD_BODY_H

/* The JSON ftwebd reads and writes (spec section 3 and 8): a task as the
 * page posts it, the page's answer to a waiting task in; the queue's
 * snapshot, the session and the ledger out. Strict and small:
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
/* a frame number's largest value (a task's frames) */
#define BODY_FRAME_MAX 9999
/* a task's snapshot text at its longest: its fields escaped (six bytes
 * a character at worst) and its keys; the head and the tail fit too */
#define BODY_TASK_JSON_MAX \
  (6 * (2 * SC_TASK_NAME_MAX + SC_TASK_FRAMES_MAX + SC_REASON_MAX) + 256)
/* the ledger's text at its longest: a record's keys and its largest
 * numbers and words (about 140 bytes) */
#define BODY_LEDGER_MAX (SC_LEDGER_TASKS * 192 + 8)

/* A posted task (POST /api/tasks) into task: every field. The names,
 * the window's safety and the rest are sc_queue_add's.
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

/* an update channel's name at its longest, NUL included ("release") */
#define BODY_CHANNEL_MAX 16

/* The update channel the page picks (POST /api/update/channel):
 * {"channel":"..."}. Whether the name is one is sc_update's to say.
 * 0, or -1 (reason says why). */
int32_t body_parse_channel(const char* text, size_t length,
                           char channel[BODY_CHANNEL_MAX],
                           char reason[BODY_REASON_MAX]);

/* The queue's snapshot:
 * {"rev":R,"boot":B,"is_park_failed":b,"tasks":[{"id","strip","kind",
 * "name","frames":[..],"state","reason","crops"}]} with frames as the
 * page sent them (an array), a piece at a time (never whole in RAM: the
 * Pico port, Part A): the head, then each task, then the tail. */
typedef struct body_snapshot {
  uint64_t revision;
  uint32_t boot;
  bool is_park_failed;
  /* the tasks (the caller's, until the last piece) */
  const sc_task_status* tasks;
  uint32_t count;
  /* the next piece: 0 the head, 1..count a task, count + 1 the tail */
  uint32_t next;
} body_snapshot;

/* a piece at its longest, NUL included */
#define BODY_SNAPSHOT_PIECE_MAX BODY_TASK_JSON_MAX

void body_begin_snapshot(body_snapshot* snapshot, uint64_t revision,
                         uint32_t boot, const sc_task_status* tasks,
                         uint32_t count, const sc_queue_status* status);

/* The next piece into out (BODY_SNAPSHOT_PIECE_MAX). Returns its
 * length, 0 after the tail. */
int32_t body_next_snapshot(body_snapshot* snapshot,
                           char out[BODY_SNAPSHOT_PIECE_MAX]);

/* The session: {"rev":R,"boot":B,"has_controller":b,"epoch":E}. Returns
 * the length, or -1 when it does not fit capacity. */
int32_t body_write_session(uint64_t revision, uint32_t boot,
                           bool has_controller, uint32_t epoch, char* out,
                           size_t capacity);

/* The ledger (GET /api/ledger), oldest first:
 * [{"boot":B,"id":N,"scan":H,"kind":"share","frame":F,"result":"done",
 * "reason":"","whole":true}] (scan the label's FNV-1a hash, a number;
 * kind, result and reason spelt as the snapshot spells them).
 * Returns the length, or -1 when it does not fit capacity. */
int32_t body_write_ledger(const sc_ledger_record* records, uint32_t count,
                          char* out, size_t capacity);

/* text as a JSON string with its quotes ('"', '\\' and control
 * characters escaped). Returns the length, or -1 when it does not fit
 * capacity. */
int32_t body_write_string(const char* text, char* out, size_t capacity);

#endif
