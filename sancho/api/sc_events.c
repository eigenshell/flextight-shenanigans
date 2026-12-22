/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_events.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_body.h"
#include "sc_thread.h"

#define LINE_ESCAPED_MAX SC_EVENTS_LINE_ESCAPED_MAX

typedef char
  escaped_bytes_per_character_match[SC_EVENTS_ESCAPED_BYTES_PER_CHARACTER_MAX ==
                                        SC_BODY_ESCAPED_BYTES_PER_CHARACTER_MAX
                                      ? 1
                                      : -1];

typedef char the_text_ring_holds_64_lines_of_the_fullest_scan
  [SC_EVENTS_TEXT_RING_BYTES >=
         SC_EVENTS_TEXT_OF_64_LINES_IN_THE_FULLEST_SCAN_MEASURED_BYTES &&
       SC_EVENTS_TEXT_RING_BYTES <= UINT16_MAX &&
       SC_EVENTS_TEXT_RING_BYTES >= SC_EVENTS_LINE_MAX
     ? 1
     : -1];

static void forget_the_oldest_line(sc_events* events) {
  events->text_bytes_used -= events->lines[events->first].text_length;
  events->first = (events->first + 1) % SC_EVENTS_RING;
  events->count--;
}

static uint16_t get_place_after_the_newest_text(const sc_events* events) {
  if(events->count == 0) return 0;
  const sc_line_event* newest =
    &events->lines[(events->first + events->count - 1) % SC_EVENTS_RING];
  uint32_t place_within_the_ring =
    ((uint32_t)newest->text_at + newest->text_length) %
    SC_EVENTS_TEXT_RING_BYTES;
  return (uint16_t)place_within_the_ring;
}

static uint16_t measure_the_text_cut_to_a_line(const char* text) {
  uint32_t length = 0;
  while(length < SC_EVENTS_LINE_MAX - 1 && text[length] != 0) length++;
  uint32_t length_under_a_line = length;
  return (uint16_t)length_under_a_line;
}

static void keep_line(sc_events* events, uint32_t task_id, const char* text) {
  uint16_t length = measure_the_text_cut_to_a_line(text);
  while(events->count == SC_EVENTS_RING ||
        events->text_bytes_used + length > SC_EVENTS_TEXT_RING_BYTES) {
    forget_the_oldest_line(events);
  }
  sc_line_event line = {events->top, task_id,
                        get_place_after_the_newest_text(events), length};
  for(uint32_t at = 0; at < length; at++) {
    events->text_ring[(line.text_at + at) % SC_EVENTS_TEXT_RING_BYTES] =
      text[at];
  }
  events->lines[(events->first + events->count) % SC_EVENTS_RING] = line;
  events->count++;
  events->text_bytes_used += length;
}

static void copy_text(const sc_events* events, const sc_line_event* line,
                      char out[SC_EVENTS_LINE_MAX]) {
  for(uint32_t at = 0; at < line->text_length; at++) {
    out[at] =
      events->text_ring[(line->text_at + at) % SC_EVENTS_TEXT_RING_BYTES];
  }
  out[line->text_length] = 0;
}

static void wake(sc_events* events) {
  sc_lock_wake(&events->lock);
  if(events->wake != NULL) events->wake(events->wake_context);
}

void sc_events_set_wake(sc_events* events,
                        sc_signal_only_wake_function* function, void* context) {
  sc_lock_take(&events->lock);
  events->wake = function;
  events->wake_context = context;
  sc_lock_give(&events->lock);
}

void sc_events_init(sc_events* events, uint32_t boot) {
  memset(events, 0, sizeof *events);
  sc_lock_init(&events->lock, "events", SC_LOCK_MAY_NEST_UNDER_SCANNER);
  events->boot = boot;
}

uint32_t sc_events_boot(sc_events* events) { return events->boot; }

uint64_t sc_events_line(sc_events* events, uint32_t task_id, const char* text) {
  sc_lock_take(&events->lock);
  events->top++;
  keep_line(events, task_id, text);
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
  events->latest_change_number_or_0_by_part[part] = events->top;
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
    cursor->last_number_taken = 0;
    cursor->newest_number_before_reader_joined = events->top;
  } else {
    cursor->last_number_taken = since;
    cursor->newest_number_before_reader_joined = 0;
  }
  sc_lock_give(&events->lock);
}

static bool find_next(const sc_events* events, const sc_events_cursor* cursor,
                      sc_event_kind* kind, uint64_t* number,
                      const sc_line_event** line) {
  uint64_t after =
    cursor->last_number_taken > cursor->newest_number_before_reader_joined
      ? cursor->last_number_taken
      : cursor->newest_number_before_reader_joined;
  uint64_t best = UINT64_MAX;
  bool is_found = false;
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
  if(events->queue_number > cursor->last_number_taken &&
     events->queue_number < best) {
    best = events->queue_number;
    *kind = SC_EVENT_QUEUE;
    is_found = true;
  }
  if(events->session_number > cursor->last_number_taken &&
     events->session_number < best) {
    best = events->session_number;
    *kind = SC_EVENT_SESSION;
    is_found = true;
  }
  for(uint32_t part = 0; part < SC_EVENTS_PARTS; part++) {
    uint64_t changed = events->latest_change_number_or_0_by_part[part];
    if(changed > after && changed < best) {
      best = changed;
      *kind = SC_EVENT_CHANGED;
      is_found = true;
    }
  }
  *number = best;
  return is_found;
}

static const char* find_changed_part_name_with_lock_held(
  const sc_events* events, uint64_t number) {
  static const char* const NAMES[SC_EVENTS_PARTS] = {"microcode", "update"};
  for(uint32_t part = 0; part < SC_EVENTS_PARTS; part++) {
    if(events->latest_change_number_or_0_by_part[part] == number)
      return NAMES[part];
  }
  return "";
}

static int write_line_event(const sc_events* events, const sc_line_event* line,
                            char out[SC_EVENTS_TEXT_MAX]) {
  static const char END[] = "}\n\n";
  char text[SC_EVENTS_LINE_MAX];
  copy_text(events, line, text);
  int length = snprintf(out, SC_EVENTS_SSE_FRAME_MAX,
                        "id: %" PRIu64 "\nevent: line\ndata: {\"id\":%" PRIu32
                        ",\"text\":",
                        line->number, line->task_id);
  if(length < 0) return length;
  int32_t escaped = sc_body_write_string(text, out + length, LINE_ESCAPED_MAX);
  if(escaped < 0) return -1;
  length += (int)escaped;
  memcpy(out + length, END, sizeof END);
  return length + (int)(sizeof END - 1);
}

static int32_t write_event_sse_text_with_lock_held(
  const sc_events* events, sc_event_kind kind, uint64_t number,
  const sc_line_event* line, char out[SC_EVENTS_TEXT_MAX]) {
  int written = 0;
  switch(kind) {
    case SC_EVENT_LINE:
      written = write_line_event(events, line, out);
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
      written =
        snprintf(out, SC_EVENTS_TEXT_MAX,
                 "id: %" PRIu64 "\nevent: changed\ndata: \"%s\"\n\n", number,
                 find_changed_part_name_with_lock_held(events, number));
      break;
  }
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
    length =
      write_event_sse_text_with_lock_held(events, *kind, *number, line, out);
    cursor->last_number_taken = *number;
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
