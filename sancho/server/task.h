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

/* lines kept; older ones are dropped */
#define TASK_RING 4096
/* a line's text at its longest, NUL included (longer: cut) */
#define TASK_LINE_MAX 320
/* task_events_read's since for a stream that names none: it gets the
 * latest queue and session events, then what comes */
#define TASK_EVENTS_FRESH UINT64_MAX
/* the room task_events_read needs for one event (the snapshot) */
#define TASK_EVENT_TEXT_MAX (BODY_SNAPSHOT_MAX + 64)

/* b[0..n) as path: written to path.tmp and renamed over it, so a reader
 * has the old file or the new one, whole, and a failed write leaves path
 * as it was. 0 or -1 */
int task_write_file(const char* path, const char* b, size_t n);

/* task_write_file with the bytes flushed to the disk (fsync, _commit on
 * Windows) before the rename: a power loss leaves the old file or the
 * new one. 0 or -1 */
int task_sync_file(const char* path, const char* b, size_t n);

/* task_sync_file with path.tmp made with mode (0600: a secret) before
 * its first byte, so path never has a wider one, whatever the umask.
 * Windows: the mode is ignored. 0 or -1 */
int task_sync_file_mode(const char* path, const char* b, size_t n,
                        unsigned mode);

/* path's old text (none: empty) with b[0..n) after it, written as
 * task_write_file does. 0 or -1 */
int task_append_file(const char* path, const char* b, size_t n);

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

/* The queue's snapshot as an event "queue" (body_write_snapshot), the
 * latest only. Returns its number. */
uint64_t task_event_queue(const sc_task_status* tasks, uint32_t count,
                          const sc_queue_status* status);

/* The session as an event "session" (body_write_session), the latest
 * only. Returns its number. */
uint64_t task_event_session(bool has_controller, uint32_t epoch);

/* The newest event's number (0: none yet). */
uint64_t task_events_top(void);

/* SSE text for the events after *since ("id: N\nevent: E\ndata: J\n\n"
 * each, in number order), waiting up to wait_ms for one. A line that
 * was dropped from the ring is skipped; of the queue and the session
 * only the latest is sent. TASK_EVENTS_FRESH: the latest queue and
 * session events at once. out holds at least TASK_EVENT_TEXT_MAX. May
 * return early (0) before wait_ms: the caller reads again.
 * Returns the bytes written (0: nothing new yet), -1 once
 * task_events_stop was called. *since moves past what was written. */
long task_events_read(uint64_t* since, char* out, size_t capacity,
                      uint32_t wait_ms);

/* Wakes every task_events_read for good (ftwebd stops). */
void task_events_stop(void);

#endif
