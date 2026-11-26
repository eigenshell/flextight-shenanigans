/* SPDX-License-Identifier: GPL-2.0-or-later */
/* task.h: whole-file writes, and the event stream's events. Every event
 * gets the next number under the events' lock; a line is kept in the
 * ring with it, a queue or session event replaces the one before. A
 * reader merges them by number. */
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
/* a line event's data at its longest: the id and the escaped text */
#define LINE_DATA_MAX (LINE_ESCAPED_MAX + 32)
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

/* A queue or session event: the latest only. */
typedef struct latest_event {
  /* its number; 0: none yet */
  uint64_t number;
  /* its data */
  char* data;
} latest_event;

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
  /* the latest snapshot and session */
  latest_event queue, session;
  /* task_events_stop was called */
  bool is_stopped;
} T;

static char g_queue_data[BODY_SNAPSHOT_MAX];
static char g_session_data[SESSION_DATA_MAX];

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
  T.queue.data = g_queue_data;
  T.session.data = g_session_data;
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

uint64_t task_event_queue(const sc_task_status* tasks, uint32_t count,
                          const sc_queue_status* status) {
  sc_lock_take(&T.lock);
  T.top++;
  if(body_write_snapshot(T.top, T.boot, tasks, count, status, T.queue.data,
                         BODY_SNAPSHOT_MAX) < 0) {
    /* cannot happen: BODY_SNAPSHOT_MAX holds every slot at its longest */
    snprintf(T.queue.data, BODY_SNAPSHOT_MAX,
             "{\"rev\":%" PRIu64 ",\"boot\":%" PRIu32 "}", T.top, T.boot);
  }
  T.queue.number = T.top;
  uint64_t number = T.top;
  sc_lock_wake(&T.lock);
  sc_lock_give(&T.lock);
  return number;
}

uint64_t task_event_session(bool has_controller, uint32_t epoch) {
  sc_lock_take(&T.lock);
  T.top++;
  body_write_session(T.top, T.boot, has_controller, epoch, T.session.data,
                     SESSION_DATA_MAX);
  T.session.number = T.top;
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

/* One event as SSE text at out + *length; false when it does not fit
 * (nothing written). */
static bool write_event(char* out, size_t capacity, size_t* length,
                        uint64_t number, const char* name, const char* data) {
  int written =
    snprintf(out + *length, capacity - *length,
             "id: %" PRIu64 "\nevent: %s\ndata: %s\n\n", number, name, data);
  /* safe: written is not negative (checked first) */
  if(written < 0 || (size_t)written >= capacity - *length) {
    out[*length] = 0;
    return false;
  }
  *length += (size_t)written;
  return true;
}

/* The events after since, merged by number, into out (lock held).
 * Returns the bytes written; *since moves past them. */
static size_t write_events(uint64_t* since, char* out, size_t capacity) {
  size_t length = 0;
  /* the first kept line after since */
  uint32_t line = 0;
  while(line < T.count &&
        T.lines[(T.first + line) % TASK_RING].number <= *since) {
    line++;
  }
  for(;;) {
    /* the smallest number of: the next line, the queue, the session */
    uint64_t best = UINT64_MAX;
    const char* name = NULL;
    const char* data = NULL;
    /* the next line's {"id":N,"text":"..."} */
    char line_data[LINE_DATA_MAX];
    if(line < T.count) {
      const line_event* next = &T.lines[(T.first + line) % TASK_RING];
      char escaped[LINE_ESCAPED_MAX];
      body_write_string(next->text, escaped, sizeof escaped);
      snprintf(line_data, sizeof line_data, "{\"id\":%" PRIu32 ",\"text\":%s}",
               next->id, escaped);
      best = next->number;
      name = "line";
      data = line_data;
    }
    if(T.queue.number > *since && T.queue.number < best) {
      best = T.queue.number;
      name = "queue";
      data = T.queue.data;
    }
    if(T.session.number > *since && T.session.number < best) {
      best = T.session.number;
      name = "session";
      data = T.session.data;
    }
    if(name == NULL) break;
    if(write_event(out, capacity, &length, best, name, data) == false) break;
    if(strcmp(name, "line") == 0) line++;
    *since = best;
  }
  return length;
}

long task_events_read(uint64_t* since, char* out, size_t capacity,
                      uint32_t wait_ms) {
  if(capacity > 0) out[0] = 0;
  sc_lock_take(&T.lock);
  if(T.is_stopped) {
    sc_lock_give(&T.lock);
    return -1;
  }
  size_t length = 0;
  /* since past the newest: a number of an earlier run (ftwebd started
   * again, rev from 0): the stream starts fresh */
  if(*since > T.top) *since = TASK_EVENTS_FRESH;
  if(*since == TASK_EVENTS_FRESH) {
    /* the latest queue and session events, in their order; the lines
     * before now are not sent */
    const latest_event* first = &T.queue;
    const latest_event* second = &T.session;
    if(second->number < first->number) {
      first = &T.session;
      second = &T.queue;
    }
    const latest_event* both[] = {first, second};
    for(uint32_t index = 0; index < 2; index++) {
      if(both[index]->number == 0) continue;
      const char* name = both[index] == &T.queue ? "queue" : "session";
      write_event(out, capacity, &length, both[index]->number, name,
                  both[index]->data);
    }
    *since = T.top;
  } else {
    /* may return early: the caller reads again */
    if(T.top <= *since) sc_lock_wait(&T.lock, wait_ms);
    if(T.is_stopped) {
      sc_lock_give(&T.lock);
      return -1;
    }
    length = write_events(since, out, capacity);
  }
  sc_lock_give(&T.lock);
  /* safe: length < capacity, which the caller keeps far below 2 GB */
  return (long)length;
}

void task_events_stop(void) {
  sc_lock_take(&T.lock);
  T.is_stopped = true;
  sc_lock_wake(&T.lock);
  sc_lock_give(&T.lock);
}
