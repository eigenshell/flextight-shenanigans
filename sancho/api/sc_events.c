/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_events.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_body.h"
#include "sc_thread.h"

/* a line's text escaped at its longest (six bytes a character) */
#define LINE_ESCAPED_MAX (6 * SC_EVENTS_LINE_MAX)

/* the readers waiting, and the hook (lock held) */
static void wake(sc_events* events) {
  sc_lock_wake(&events->lock);
  if(events->wake != NULL) events->wake(events->wake_context);
}

void sc_events_set_wake(sc_events* events, sc_wake_function* function,
                        void* context) {
  sc_lock_take(&events->lock);
  events->wake = function;
  events->wake_context = context;
  sc_lock_give(&events->lock);
}

void sc_events_init(sc_events* events, uint32_t boot) {
  memset(events, 0, sizeof *events);
  sc_lock_init(&events->lock);
  events->boot = boot;
}

uint32_t sc_events_boot(sc_events* events) { return events->boot; }

uint64_t sc_events_line(sc_events* events, uint32_t id, const char* text) {
  sc_lock_take(&events->lock);
  events->top++;
  uint32_t index;
  if(events->count < SC_EVENTS_RING) {
    index = (events->first + events->count) % SC_EVENTS_RING;
    events->count++;
  } else {
    /* the oldest goes */
    index = events->first;
    events->first = (events->first + 1) % SC_EVENTS_RING;
  }
  sc_line_event* line = &events->lines[index];
  line->number = events->top;
  line->id = id;
  snprintf(line->text, sizeof line->text, "%s", text);
  uint64_t number = events->top;
  wake(events);
  sc_lock_give(&events->lock);
  return number;
}

uint64_t sc_events_queue(sc_events* events) {
  sc_lock_take(&events->lock);
  events->top++;
  events->queue_number = events->top;
  uint64_t number = events->top;
  wake(events);
  sc_lock_give(&events->lock);
  return number;
}

uint64_t sc_events_session(sc_events* events, bool has_controller,
                           uint32_t epoch) {
  sc_lock_take(&events->lock);
  events->top++;
  sc_body_write_session(events->top, events->boot, has_controller, epoch,
                        events->session, SC_EVENTS_SESSION_MAX);
  events->session_number = events->top;
  uint64_t number = events->top;
  wake(events);
  sc_lock_give(&events->lock);
  return number;
}

uint64_t sc_events_changed(sc_events* events, sc_events_part part) {
  sc_lock_take(&events->lock);
  events->top++;
  events->changed_numbers[part] = events->top;
  uint64_t number = events->top;
  wake(events);
  sc_lock_give(&events->lock);
  return number;
}

uint64_t sc_events_top(sc_events* events) {
  sc_lock_take(&events->lock);
  uint64_t top = events->top;
  sc_lock_give(&events->lock);
  return top;
}

void sc_events_start(sc_events* events, sc_events_cursor* cursor,
                     uint64_t since) {
  sc_lock_take(&events->lock);
  if(since == SC_EVENTS_FRESH || since > events->top) {
    /* the latest queue and session (any number), then lines and
     * changes from now */
    cursor->since = 0;
    cursor->line_floor = events->top;
  } else {
    cursor->since = since;
    cursor->line_floor = 0;
  }
  sc_lock_give(&events->lock);
}

/* The cursor's next event (lock held): its kind and number, a line's
 * record; false when there is none yet. */
static bool find_next(const sc_events* events, const sc_events_cursor* cursor,
                      sc_event_kind* kind, uint64_t* number,
                      const sc_line_event** line) {
  uint64_t after =
    cursor->since > cursor->line_floor ? cursor->since : cursor->line_floor;
  uint64_t best = UINT64_MAX;
  bool is_found = false;
  /* the first kept line after: the ring is in number order */
  for(uint32_t at = 0; at < events->count; at++) {
    const sc_line_event* next =
      &events->lines[(events->first + at) % SC_EVENTS_RING];
    if(next->number <= after) continue;
    best = next->number;
    *kind = SC_EVENT_LINE;
    *line = next;
    is_found = true;
    break;
  }
  if(events->queue_number > cursor->since && events->queue_number < best) {
    best = events->queue_number;
    *kind = SC_EVENT_QUEUE;
    is_found = true;
  }
  if(events->session_number > cursor->since && events->session_number < best) {
    best = events->session_number;
    *kind = SC_EVENT_SESSION;
    is_found = true;
  }
  for(uint32_t part = 0; part < SC_EVENTS_PARTS; part++) {
    uint64_t changed = events->changed_numbers[part];
    if(changed > after && changed < best) {
      best = changed;
      *kind = SC_EVENT_CHANGED;
      is_found = true;
    }
  }
  *number = best;
  return is_found;
}

/* the part a change's number is of (lock held) */
static const char* changed_name(const sc_events* events, uint64_t number) {
  static const char* const NAMES[SC_EVENTS_PARTS] = {"microcode", "update"};
  for(uint32_t part = 0; part < SC_EVENTS_PARTS; part++) {
    if(events->changed_numbers[part] == number) return NAMES[part];
  }
  return "";
}

/* The event's SSE text into out (lock held): a line, the session or a
 * change whole, the queue its head; the length. */
static int32_t write_event(const sc_events* events, sc_event_kind kind,
                           uint64_t number, const sc_line_event* line,
                           char out[SC_EVENTS_TEXT_MAX]) {
  char escaped[LINE_ESCAPED_MAX];
  int written = 0;
  switch(kind) {
    case SC_EVENT_LINE:
      sc_body_write_string(line->text, escaped, sizeof escaped);
      written = snprintf(out, SC_EVENTS_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: line\ndata: {\"id\":%" PRIu32
                         ",\"text\":%s}\n\n",
                         number, line->id, escaped);
      break;
    case SC_EVENT_QUEUE:
      written = snprintf(out, SC_EVENTS_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: queue\ndata: ", number);
      break;
    case SC_EVENT_SESSION:
      written = snprintf(out, SC_EVENTS_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: session\ndata: %s\n\n",
                         number, events->session);
      break;
    case SC_EVENT_CHANGED:
      written = snprintf(out, SC_EVENTS_TEXT_MAX,
                         "id: %" PRIu64 "\nevent: changed\ndata: \"%s\"\n\n",
                         number, changed_name(events, number));
      break;
  }
  /* cannot be cut: SC_EVENTS_TEXT_MAX holds a line escaped at its
   * longest */
  return written < 0 || written >= SC_EVENTS_TEXT_MAX ? 0 : (int32_t)written;
}

int32_t sc_events_next(sc_events* events, sc_events_cursor* cursor,
                       char out[SC_EVENTS_TEXT_MAX], uint32_t wait_ms,
                       sc_event_kind* kind, uint64_t* number) {
  const sc_line_event* line = NULL;
  bool is_found = false;
  out[0] = 0;
  sc_lock_take(&events->lock);
  if(events->is_stopped == false) {
    is_found = find_next(events, cursor, kind, number, &line);
    /* may return early: the caller asks again */
    if(is_found == false && wait_ms > 0) sc_lock_wait(&events->lock, wait_ms);
  }
  if(events->is_stopped) {
    sc_lock_give(&events->lock);
    return -1;
  }
  if(is_found == false)
    is_found = find_next(events, cursor, kind, number, &line);
  int32_t length = 0;
  if(is_found) {
    length = write_event(events, *kind, *number, line, out);
    cursor->since = *number;
  }
  sc_lock_give(&events->lock);
  return length;
}

uint64_t sc_events_wait(sc_events* events, uint64_t since, uint32_t wait_ms) {
  sc_lock_take(&events->lock);
  if(events->top == since && events->is_stopped == false) {
    sc_lock_wait(&events->lock, wait_ms);
  }
  uint64_t top = events->top;
  sc_lock_give(&events->lock);
  return top;
}

void sc_events_stop(sc_events* events) {
  sc_lock_take(&events->lock);
  events->is_stopped = true;
  wake(events);
  sc_lock_give(&events->lock);
}
