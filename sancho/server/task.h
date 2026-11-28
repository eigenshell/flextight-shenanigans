/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The page's files written whole (task_write_file), and the event
 * stream's events (GET /api/tasks/events): one numbering (rev) for
 * every event ftwebd sends. A line of a task (its progress, its
 * scanner's messages) is kept in a ring of TASK_RING; of the queue's
 * snapshot and the session only the latest is kept (a newer one says
 * everything an older one did). Thread-safe: one lock (the ring's). */
#ifndef FTWEBD_TASK_H
#define FTWEBD_TASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "body.h"
#include "sc_queue.h"

/* lines kept; older ones are dropped. The page shows the newest only
 * and a stream that comes back reads the state from the queue and
 * session events, so a short ring will do (the Pico's RAM: the Pico
 * port, Part A) */
#define TASK_RING 64
/* a line's text at its longest, NUL included (longer: cut) */
#define TASK_LINE_MAX 256
/* task_start_events's since for a stream that names none: it gets the
 * latest queue and session events, then what comes */
#define TASK_EVENTS_FRESH UINT64_MAX
/* the room task_next_event needs: a line event (its text escaped, six
 * bytes a character, the id and the SSE words), or the session's */
#define TASK_EVENT_TEXT_MAX (6 * TASK_LINE_MAX + 128)

/* b[0..n) as path: written to path.tmp and renamed over it, so a reader
 * has the old file or the new one, whole, and a failed write leaves path
 * as it was. 0 or -1 */
int task_write_file(const char* path, const char* b, size_t n);

/* task_write_file with the bytes flushed to the disk (fsync) before
 * the rename: a power loss leaves the old file or the new one. 0 or
 * -1 */
int task_sync_file(const char* path, const char* b, size_t n);

/* localtime(when) copied into out under one lock: ftwebd's HTTP
 * threads and the executor share localtime's struct (C99 has no
 * localtime_r). 0, or -1 (out zeroed). */
int task_local_time(time_t when, struct tm* out);

/* Makes the event lock ready (before any thread uses the events).
 * boot: this run's id, sent next to rev in the queue and session
 * events (rev starts again at 0 when ftwebd starts again: a page tells
 * a new run's events from stale ones by it). */
void task_init(uint32_t boot);

/* This run's id (task_init). */
uint32_t task_boot(void);

/* A line of task id (0: none, ftwebd's own) as an event "line":
 * {"id":N,"text":"..."}. Returns its number. */
uint64_t task_event_line(uint32_t id, const char* text);

/* The queue changed: an event "queue", the latest only. Its snapshot is
 * written when it is sent, from the queue as it is then
 * (body_next_snapshot, rev its number). Returns its number. */
uint64_t task_event_queue(void);

/* The session as an event "session" (body_write_session), the latest
 * only. Returns its number. */
uint64_t task_event_session(bool has_controller, uint32_t epoch);

/* The newest event's number (0: none yet). */
uint64_t task_events_top(void);

/* What an event is. */
typedef enum task_event_kind {
  TASK_EVENT_LINE,
  TASK_EVENT_QUEUE,
  TASK_EVENT_SESSION
} task_event_kind;

/* One event stream's place: the last event it was given, and (a fresh
 * stream) the lines from before it began, which it skips. */
typedef struct task_cursor {
  uint64_t since;
  uint64_t line_floor;
} task_cursor;

/* A stream from after since. TASK_EVENTS_FRESH, or a number past the
 * newest (an earlier run's: ftwebd started again, rev from 0): the
 * latest queue and session events first, in their order, then what
 * comes; the lines before now are not sent. */
void task_start_events(task_cursor* cursor, uint64_t since);

/* The stream's next event, in number order, as SSE text into out
 * (TASK_EVENT_TEXT_MAX): a line or the session whole ("id: N\nevent:
 * E\ndata: J\n\n"), a queue event only its head ("id: N\nevent:
 * queue\ndata: "), after which the caller writes the snapshot (rev N)
 * and "\n\n". A line dropped from the ring is skipped; of the queue and
 * the session only the latest is sent. Waits up to wait_ms when there
 * is none; may return early (0): the caller asks again. Returns the
 * bytes (0: nothing new yet), -1 once task_events_stop was called;
 * *kind and *number the event's. */
long task_next_event(task_cursor* cursor, char out[TASK_EVENT_TEXT_MAX],
                     uint32_t wait_ms, task_event_kind* kind, uint64_t* number);

/* Wakes every task_next_event for good (ftwebd stops). */
void task_events_stop(void);

#endif
