/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The event stream's events (GET /api/tasks/events), on any platform.
 * Every event gets the next number under the lock; a line is kept in the
 * ring with it, a queue or session event replaces the one before (a queue
 * event keeps only its number: its snapshot is rendered as it is sent,
 * sc_api_snapshot), and so does a change of a part (sc_events_changed:
 * the page asks that part's route again). A reader (a cursor) takes them one at
 * a time, merged by number. A producer on any thread or core; the lock is
 * sc_thread's. */
#ifndef SC_EVENTS_H
#define SC_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_thread.h"

/* the lines kept for a reader that comes back (since=, Last-Event-ID) */
#define SC_EVENTS_RING 64
/* a line's text at its longest, NUL included (longer: cut) */
#define SC_EVENTS_LINE_MAX 256
/* a cursor's since: the latest queue and session events, then what
 * comes */
#define SC_EVENTS_FRESH UINT64_MAX
/* an event's text at its longest, NUL included: a line escaped at its
 * longest (six bytes a character) and its frame */
#define SC_EVENTS_TEXT_MAX (6 * SC_EVENTS_LINE_MAX + 128)
/* a session event's data at its longest, NUL included */
#define SC_EVENTS_SESSION_MAX 96

/* Called with the lock held at every change a reader waits on (from
 * any thread): it may only signal (a byte down a pipe, a flag), never
 * call back in. */
#ifndef SC_WAKE_FUNCTION
#define SC_WAKE_FUNCTION
typedef void sc_wake_function(void* context);
#endif

typedef enum sc_event_kind {
  SC_EVENT_LINE,
  SC_EVENT_QUEUE,
  SC_EVENT_SESSION,
  SC_EVENT_CHANGED
} sc_event_kind;

/* The parts whose state the page asks for on a change ("event: changed",
 * data the part's name as a JSON string): what it waits on, never
 * asked again by time. */
typedef enum sc_events_part {
  /* GET /setup/microcode: the scanner seen, the stored image, the
   * upload */
  SC_EVENTS_MICROCODE,
  /* GET /api/update: the check, the download (whole percents), the
   * install */
  SC_EVENTS_UPDATE,
  SC_EVENTS_PARTS
} sc_events_part;

/* One line event, kept as it came: escaped only when sent. */
typedef struct sc_line_event {
  uint64_t number;
  /* the task's id (0: Sancho's own) */
  uint32_t id;
  char text[SC_EVENTS_LINE_MAX];
} sc_line_event;

typedef struct sc_events {
  /* guards everything below */
  sc_lock lock;
  /* the newest event's number */
  uint64_t top;
  /* this run's id */
  uint32_t boot;
  /* the lines, oldest at first; how many */
  sc_line_event lines[SC_EVENTS_RING];
  uint32_t first, count;
  /* the latest queue and session events' numbers (0: none yet), the
   * session's data */
  uint64_t queue_number, session_number;
  char session[SC_EVENTS_SESSION_MAX];
  /* each part's latest change's number (0: none yet) */
  uint64_t changed_numbers[SC_EVENTS_PARTS];
  /* sc_events_stop was called */
  bool is_stopped;
  /* told of each event (NULL: no one) */
  sc_wake_function* wake;
  void* wake_context;
} sc_events;

/* A reader's place: the last number it took; lines and changes at or
 * below line_floor are not its (a fresh reader's: only what comes). */
typedef struct sc_events_cursor {
  uint64_t since;
  uint64_t line_floor;
} sc_events_cursor;

void sc_events_init(sc_events* events, uint32_t boot);

/* wake told of each event and of the stop, from now on */
void sc_events_set_wake(sc_events* events, sc_wake_function* wake,
                        void* context);

/* this run's id (the snapshot's and the session's "boot") */
uint32_t sc_events_boot(sc_events* events);

/* Each returns the event's number. */
uint64_t sc_events_line(sc_events* events, uint32_t id, const char* text);
uint64_t sc_events_queue(sc_events* events);
uint64_t sc_events_session(sc_events* events, bool has_controller,
                           uint32_t epoch);
uint64_t sc_events_changed(sc_events* events, sc_events_part part);

/* the newest event's number */
uint64_t sc_events_top(sc_events* events);

/* cursor at since: the events after it, if the ring still holds them;
 * SC_EVENTS_FRESH (or a number from before a restart, past the top):
 * the latest queue and session events, then lines and changes from
 * now */
void sc_events_start(sc_events* events, sc_events_cursor* cursor,
                     uint64_t since);

/* The cursor's next event as SSE text into out: a line, the session or
 * a change whole; a queue event only its head ("id: N\nevent: queue\ndata: ",
 * the snapshot and "\n\n" the caller's). kind and number say which.
 * Waits up to wait_ms for one (0: never waits; may return early).
 * Returns its length, 0 none yet, -1 the events stopped. */
int32_t sc_events_next(sc_events* events, sc_events_cursor* cursor,
                       char out[SC_EVENTS_TEXT_MAX], uint32_t wait_ms,
                       sc_event_kind* kind, uint64_t* number);

/* Waits up to wait_ms (may return early) for an event after number
 * since (sc_events_top's); returns the top then. A reader of its own
 * thread waits here between its pulls. */
uint64_t sc_events_wait(sc_events* events, uint64_t since, uint32_t wait_ms);

/* every reader's next is -1 from now on (a waiting one wakes) */
void sc_events_stop(sc_events* events);

#endif
