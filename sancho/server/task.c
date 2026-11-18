/* SPDX-License-Identifier: GPL-2.0-or-later */
/* task.h: whole-file writes, and the event stream's events. Every event
 * gets the next number under the events' lock; a line is kept in the
 * ring with it, a queue or session event replaces the one before. A
 * reader merges them by number. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
/* fileno, fsync */
#define _POSIX_C_SOURCE 200809L
#endif
#include "task.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "body.h"
#include "http.h"
#include "sc_thread.h"
#ifdef _WIN32
#include <io.h>
#include <windows.h> /* after http.h's winsock2.h */
#endif
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* a line's text escaped at its longest (six bytes a character) */
#define LINE_ESCAPED_MAX (6 * TASK_LINE_MAX)
/* a line event's data at its longest: the id and the escaped text */
#define LINE_DATA_MAX (LINE_ESCAPED_MAX + 32)
/* a session event's data */
#define SESSION_DATA_MAX 96

/* One line event. */
typedef struct line_event {
  /* its number */
  uint64_t number;
  /* {"id":N,"text":"..."} */
  char data[LINE_DATA_MAX];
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
#ifdef _WIN32
  /* rename() does not replace an existing file there. Readers share
   * delete (http_fopen_read); anything else holding path briefly (a
   * virus scanner, an indexer): a few tries */
  int i;
  for(i = 0; !rc && !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING); i++) {
    DWORD e = GetLastError();
    if(i == 9 || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED))
      rc = 1;
    else
      Sleep(20);
  }
#else
  rc = rc || rename(tmp, path) != 0;
#endif
  if(rc) remove(tmp);
  return rc ? -1 : 0;
}

/* f's bytes on the disk, not only in the system's cache: 0 or -1 */
static int sync_file(FILE* f) {
  if(fflush(f) != 0) return -1;
#ifdef _WIN32
  return _commit(_fileno(f)) == 0 ? 0 : -1;
#else
  return fsync(fileno(f)) == 0 ? 0 : -1;
#endif
}

/* path.tmp opened for writing: with mode from the start when mode >= 0
 * (a stale path.tmp included, whatever the umask; ignored on Windows),
 * else as fopen makes it. NULL on an error */
static FILE* open_tmp(const char* tmp, int mode) {
#ifndef _WIN32
  if(mode >= 0) {
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
    if(fd < 0) return NULL;
    FILE* f = fchmod(fd, (mode_t)mode) == 0 ? fdopen(fd, "wb") : NULL;
    if(f == NULL) close(fd);
    return f;
  }
#else
  (void)mode;
#endif
  return fopen(tmp, "wb");
}

/* path.tmp written (synced when is_synced; mode as open_tmp), renamed
 * over path */
static int write_whole(const char* path, const char* b, size_t n, int is_synced,
                       int mode) {
  char tmp[420];
  FILE* f;
  int rc;
  if((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp) return -1;
  pthread_mutex_lock(&file_mu);
  f = open_tmp(tmp, mode);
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
  return write_whole(path, b, n, 0, -1);
}

int task_sync_file(const char* path, const char* b, size_t n) {
  return write_whole(path, b, n, 1, -1);
}

int task_sync_file_mode(const char* path, const char* b, size_t n,
                        unsigned mode) {
  return write_whole(path, b, n, 1, (int)(mode & 07777));
}

int task_append_file(const char* path, const char* b, size_t n) {
  FILE* old = http_fopen_read(path);
  long old_length = 0;
  if(old != NULL) {
    if(fseek(old, 0, SEEK_END) != 0 ||
       (old_length = ftell(old)) < 0 ||
       fseek(old, 0, SEEK_SET) != 0) {
      fclose(old);
      return -1;
    }
  }
  /* safe: old_length is not negative (checked above) */
  size_t total = (size_t)old_length + n;
  char* text = malloc(total + 1);
  if(text == NULL) {
    if(old != NULL) fclose(old);
    return -1;
  }
  /* safe: as above */
  if(old != NULL &&
     fread(text, 1, (size_t)old_length, old) != (size_t)old_length) {
    fclose(old);
    free(text);
    return -1;
  }
  if(old != NULL) fclose(old);
  /* safe: as above */
  memcpy(text + (size_t)old_length, b, n);
  int answer = task_write_file(path, text, total);
  free(text);
  return answer;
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
  char cut[TASK_LINE_MAX];
  snprintf(cut, sizeof cut, "%s", text);
  char escaped[LINE_ESCAPED_MAX];
  body_write_string(cut, escaped, sizeof escaped);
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
  snprintf(line->data, sizeof line->data, "{\"id\":%" PRIu32 ",\"text\":%s}",
           id, escaped);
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
    if(line < T.count) {
      const line_event* next = &T.lines[(T.first + line) % TASK_RING];
      best = next->number;
      name = "line";
      data = next->data;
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
