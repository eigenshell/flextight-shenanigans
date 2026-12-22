/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_EVENTS_H
#define SC_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_thread.h"

#define SC_EVENTS_RING 64
#define SC_EVENTS_LINE_MAX 256
#define SC_EVENTS_TEXT_OF_64_LINES_IN_THE_FULLEST_SCAN_MEASURED_BYTES 2710
#define SC_EVENTS_TEXT_RING_BYTES 4096
#define SC_EVENTS_FRESH UINT64_MAX
#define SC_EVENTS_ESCAPED_BYTES_PER_CHARACTER_MAX 6
#define SC_EVENTS_LINE_ESCAPED_MAX \
  (SC_EVENTS_ESCAPED_BYTES_PER_CHARACTER_MAX * SC_EVENTS_LINE_MAX)
#define SC_EVENTS_SSE_FRAME_MAX 128
#define SC_EVENTS_TEXT_MAX \
  (SC_EVENTS_LINE_ESCAPED_MAX + SC_EVENTS_SSE_FRAME_MAX)
#define SC_EVENTS_SESSION_MAX 96

#ifndef SC_WAKE_FUNCTION
#define SC_WAKE_FUNCTION
typedef void sc_signal_only_wake_function(void* context);
#endif

typedef enum sc_event_kind {
  SC_EVENT_LINE,
  SC_EVENT_QUEUE,
  SC_EVENT_SESSION,
  SC_EVENT_CHANGED
} sc_event_kind;

typedef enum sc_events_part {
  SC_EVENTS_SETUP_MICROCODE,
  SC_EVENTS_API_UPDATE,
  SC_EVENTS_PARTS
} sc_events_part;

typedef struct sc_line_event {
  uint64_t number;
  uint32_t task_id;
  uint16_t text_at;
  uint16_t text_length;
} sc_line_event;

typedef struct sc_events {
  sc_lock lock;
  uint64_t top;
  uint32_t boot;
  sc_line_event lines[SC_EVENTS_RING];
  uint32_t first, count;
  char text_ring[SC_EVENTS_TEXT_RING_BYTES];
  uint32_t text_bytes_used;
  uint64_t queue_number, session_number;
  char session[SC_EVENTS_SESSION_MAX];
  uint64_t latest_change_number_or_0_by_part[SC_EVENTS_PARTS];
  bool is_stopped;
  sc_signal_only_wake_function* wake;
  void* wake_context;
} sc_events;

typedef struct sc_events_cursor {
  uint64_t last_number_taken;
  uint64_t newest_number_before_reader_joined;
} sc_events_cursor;

void sc_events_init(sc_events* events, uint32_t boot);

void sc_events_set_wake(sc_events* events, sc_signal_only_wake_function* wake,
                        void* context);

uint32_t sc_events_boot(sc_events* events);

uint64_t sc_events_line(sc_events* events, uint32_t task_id, const char* text);
uint64_t sc_events_queue(sc_events* events);
uint64_t sc_events_session(sc_events* events, bool has_controller,
                           uint32_t epoch);
uint64_t sc_events_changed(sc_events* events, sc_events_part part);

uint64_t sc_events_top(sc_events* events);

void sc_events_start(sc_events* events, sc_events_cursor* cursor,
                     uint64_t since);

int32_t sc_events_next(sc_events* events, sc_events_cursor* cursor,
                       char out[SC_EVENTS_TEXT_MAX], uint32_t wait_ms,
                       sc_event_kind* kind, uint64_t* number);

uint64_t sc_events_wait(sc_events* events, uint64_t since, uint32_t wait_ms);

void sc_events_stop(sc_events* events);

#endif
