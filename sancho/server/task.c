/* SPDX-License-Identifier: GPL-2.0-or-later */
/* task.h: whole-file writes, and the event stream's events. Every event
 * gets the next number under the events' lock; a line is kept in the
 * ring with it, a queue or session event replaces the one before (a
 * queue event keeps only its number: its snapshot is written when sent).
 * A reader takes them one at a time, merged by number. */
#ifndef _POSIX_C_SOURCE
/* fileno, fsync */
#define _POSIX_C_SOURCE 200809L
#endif
#include "task.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "body.h"
#include "sc_thread.h"

/* a line's text escaped at its longest (six bytes a character) */
#define LINE_ESCAPED_MAX (6 * TASK_LINE_MAX)
/* a session event's data */
#define SESSION_DATA_MAX 96

/* One line event, kept as it came: escaped only when sent. */
typedef struct line_event {
  /* its number */
  uint64_t number;
  /* the task's id (0: ftwebd's own) */
  uint32_t id;
  /* the text, cut to TASK_LINE_MAX */
  char text[TASK_LINE_MAX];
} line_event;

static struct {
  /* guards everything below */
  sc_lock lock;
  /* the newest event's number */
  uint64_t top;
  /* this run's id (task_init) */
  uint32_t boot;
  /* the lines, oldest at first; count of them */
  line_event lines[TASK_RING];
  uint32_t first, count;
  /* the latest queue and session events' numbers (0: none yet), the
   * session's data */
  uint64_t queue_number, session_number;
  char session[SESSION_DATA_MAX];
  /* task_events_stop was called */
  bool is_stopped;
} T;

/* every file ftwebd writes goes to path.tmp and is renamed over path:
 * a reader (a GET in flight) has the old file or the new one, whole,
 * never one cut short by the write (the page PUTs strip.preview.job
 * while it polls it). file_mu keeps two writers of one path off one
 * path.tmp; it is taken last */
static pthread_mutex_t file_mu = PTHREAD_MUTEX_INITIALIZER;

/* under file_mu: tmp (closed; rc its write's result) renamed over path,
 * or removed; 0 or -1 */
static int replace(const char* tmp, const char* path, int rc) {
  rc = rc || rename(tmp, path) != 0;
  if(rc) remove(tmp);
  return rc ? -1 : 0;
}

/* f's bytes on the disk, not only in the system's cache: 0 or -1 */
static int sync_file(FILE* f) {
  if(fflush(f) != 0) return -1;
  return fsync(fileno(f)) == 0 ? 0 : -1;
}

/* path.tmp written (synced when is_synced), renamed over path */
static int write_whole(const char* path, const char* b, size_t n,
                       int is_synced) {
  char tmp[420];
  FILE* f;
  int rc;
  if((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp) return -1;
  pthread_mutex_lock(&file_mu);
  f = fopen(tmp, "wb");
  if(!f) {
    pthread_mutex_unlock(&file_mu);
    return -1;
  }
  rc = fwrite(b, 1, n, f) != n;
  if(is_synced) rc |= sync_file(f) != 0;
  rc |= fclose(f) != 0;
  rc = replace(tmp, path, rc);
  pthread_mutex_unlock(&file_mu);
  return rc;
}

int task_write_file(const char* path, const char* b, size_t n) {
  return write_whole(path, b, n, 0);
}

int task_sync_file(const char* path, const char* b, size_t n) {
  return write_whole(path, b, n, 1);
}

static pthread_mutex_t time_mu = PTHREAD_MUTEX_INITIALIZER;

int task_local_time(time_t when, struct tm* out) {
  pthread_mutex_lock(&time_mu);
  struct tm* local = localtime(&when);
  if(local != NULL) *out = *local;
  pthread_mutex_unlock(&time_mu);
  if(local == NULL) {
    memset(out, 0, sizeof *out);
    return -1;
  }
  return 0;
}

void task_init(uint32_t boot) {
  sc_lock_init(&T.lock);
  T.boot = boot;
}

uint32_t task_boot(void) { return T.boot; }

uint64_t task_event_line(uint32_t id, const char* text) {
  sc_lock_take(&T.lock);
  T.top++;
  uint32_t index;
  if(T.count < TASK_RING) {
    index = (T.first + T.count) % TASK_RING;
    T.count++;
  } else {
    /* the oldest goes */
    index = T.first;
    T.first = (T.first + 1) % TASK_RING;
  }
  line_event* line = &T.lines[index];
  line->number = T.top;
  line->id = id;
  snprintf(line->text, sizeof line->text, "%s", text);
  uint64_t number = T.top;
  sc_lock_wake(&T.lock);
  sc_lock_give(&T.lock);
  return number;
}

uint64_t task_event_queue(void) {
  sc_lock_take(&T.lock);
  T.top++;
  T.queue_number = T.top;
  uint64_t number = T.top;
  sc_lock_wake(&T.lock);
  sc_lock_give(&T.lock);
  return number;
}

uint64_t task_event_session(bool has_controller, uint32_t epoch) {
  sc_lock_take(&T.lock);
  T.top++;
  body_write_session(T.top, T.boot, has_controller, epoch, T.session,
                     SESSION_DATA_MAX);
  T.session_number = T.top;
  uint64_t number = T.top;
  sc_lock_wake(&T.lock);
  sc_lock_give(&T.lock);
  return number;
}

uint64_t task_events_top(void) {
  sc_lock_take(&T.lock);
  uint64_t top = T.top;
  sc_lock_give(&T.lock);
  return top;
}

void task_start_events(task_cursor* cursor, uint64_t since) {
  sc_lock_take(&T.lock);
  if(since == TASK_EVENTS_FRESH || since > T.top) {
    /* the latest queue and session (any number), then lines from now */
    cursor->since = 0;
    cursor->line_floor = T.top;
  } else {
    cursor->since = since;
    cursor->line_floor = 0;
  }
  sc_lock_give(&T.lock);
}

/* The cursor's next event (lock held): its kind and number, a line's
 * record; false when there is none yet. */
static bool find_next(const task_cursor* cursor, task_event_kind* kind,
                      uint64_t* number, const line_event** line) {
  uint64_t after =
    cursor->since > cursor->line_floor ? cursor->since : cursor->line_floor;
  uint64_t best = UINT64_MAX;
  bool is_found = false;
  /* the first kept line after: the ring is in number order */
  for(uint32_t at = 0; at < T.count; at++) {
    const line_event* next = &T.lines[(T.first + at) % TASK_RING];
    if(next->number <= after) continue;
    best = next->number;
    *kind = TASK_EVENT_LINE;
    *line = next;
    is_found = true;
    break;
  }
  if(T.queue_number > cursor->since && T.queue_number < best) {
    best = T.queue_number;
    *kind = TASK_EVENT_QUEUE;
    is_found = true;
  }
  if(T.session_number > cursor->since && T.session_number < best) {
    best = T.session_number;
    *kind = TASK_EVENT_SESSION;
    is_found = true;
  }
  *number = best;
  return is_found;
}

/* The event's SSE text into out (lock held): a line or the session
 * whole, the queue its head; the length. */
static long write_event(task_event_kind kind, uint64_t number,
                        const line_event* line, char out[TASK_EVENT_TEXT_MAX]) {
  char escaped[LINE_ESCAPED_MAX];
  int written = 0;
  switch(kind) {
    case TASK_EVENT_LINE:
      body_write_string(line->text, escaped, sizeof escaped);
      written = snprintf(out, TASK_EVENT_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: line\ndata: {\"id\":%" PRIu32
                         ",\"text\":%s}\n\n",
                         number, line->id, escaped);
      break;
    case TASK_EVENT_QUEUE:
      written = snprintf(out, TASK_EVENT_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: queue\ndata: ", number);
      break;
    case TASK_EVENT_SESSION:
      written = snprintf(out, TASK_EVENT_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: session\ndata: %s\n\n",
                         number, T.session);
      break;
  }
  /* cannot be cut: TASK_EVENT_TEXT_MAX holds a line escaped at its
   * longest */
  return written < 0 || written >= TASK_EVENT_TEXT_MAX ? 0 : written;
}

long task_next_event(task_cursor* cursor, char out[TASK_EVENT_TEXT_MAX],
                     uint32_t wait_ms, task_event_kind* kind,
                     uint64_t* number) {
  const line_event* line = NULL;
  bool is_found = false;
  out[0] = 0;
  sc_lock_take(&T.lock);
  if(T.is_stopped == false) {
    is_found = find_next(cursor, kind, number, &line);
    /* may return early: the caller asks again */
    if(is_found == false) sc_lock_wait(&T.lock, wait_ms);
  }
  if(T.is_stopped) {
    sc_lock_give(&T.lock);
    return -1;
  }
  if(is_found == false) is_found = find_next(cursor, kind, number, &line);
  long length = 0;
  if(is_found) {
    length = write_event(*kind, *number, line, out);
    cursor->since = *number;
  }
  sc_lock_give(&T.lock);
  return length;
}

void task_events_stop(void) {
  sc_lock_take(&T.lock);
  T.is_stopped = true;
  sc_lock_wake(&T.lock);
  sc_lock_give(&T.lock);
}
