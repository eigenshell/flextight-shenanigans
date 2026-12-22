/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_events.h"
#include "test/ftest.h"

static sc_events g_events;
static char g_out[SC_EVENTS_TEXT_MAX];

static int32_t next(sc_events_cursor* cursor, sc_event_kind* kind,
                    uint64_t* number) {
  return sc_events_next(&g_events, cursor, g_out, 0, kind, number);
}

static void test_texts_in_number_order_and_a_newer_queue_event_replaces(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 7);
  CHECK(sc_events_boot(&g_events) == 7);
  CHECK(sc_events_session(&g_events, true, 2) == 1);
  CHECK(sc_events_queue(&g_events) == 2);
  CHECK(sc_events_line(&g_events, 5, "say \"hi\"\n") == 3);
  CHECK(sc_events_top(&g_events) == 3);
  sc_events_start(&g_events, &cursor, 0);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_SESSION &&
        number == 1);
  CHECK(strcmp(g_out,
               "id: 1\nevent: session\ndata: {\"rev\":1,\"boot\":7,"
               "\"has_controller\":true,\"epoch\":2}\n\n") == 0);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 2);
  CHECK(strcmp(g_out, "id: 2\nevent: queue\ndata: ") == 0);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_LINE && number == 3);
  CHECK(strcmp(g_out,
               "id: 3\nevent: line\ndata: {\"id\":5,\"text\":"
               "\"say \\\"hi\\\"\\u000a\"}\n\n") == 0);
  CHECK(next(&cursor, &kind, &number) == 0 && g_out[0] == 0);
  CHECK(sc_events_queue(&g_events) == 4);
  CHECK(sc_events_queue(&g_events) == 5);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 5);
  CHECK(next(&cursor, &kind, &number) == 0);
}

static void test_fresh_gets_latest_then_new_lines_resume_after_since(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_line(&g_events, 0, "old");
  sc_events_queue(&g_events);
  sc_events_session(&g_events, false, 0);
  sc_events_start(&g_events, &cursor, SC_EVENTS_FRESH);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 2);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_SESSION &&
        number == 3);
  CHECK(next(&cursor, &kind, &number) == 0);
  sc_events_line(&g_events, 0, "new");
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_LINE && number == 4);
  CHECK(strstr(g_out, "\"new\"") != NULL);
  sc_events_start(&g_events, &cursor, 99);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 2);
  sc_events_start(&g_events, &cursor, 3);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 4);
  CHECK(next(&cursor, &kind, &number) == 0);
}

static void test_ring_drops_its_oldest_lines(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  char text[16];
  sc_events_init(&g_events, 1);
  for(int i = 1; i <= SC_EVENTS_RING + 3; i++) {
    snprintf(text, sizeof text, "l%d", i);
    sc_events_line(&g_events, 0, text);
  }
  sc_events_start(&g_events, &cursor, 0);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 4);
  uint32_t lines = 1;
  uint64_t last = number;
  while(next(&cursor, &kind, &number) > 0) {
    lines++;
    last = number;
  }
  CHECK(lines == SC_EVENTS_RING && last == SC_EVENTS_RING + 3);
}

#define MODEL_LINES 3000
#define MODEL_LINE_MAX 300

static uint32_t next_model_number(void) {
  static uint32_t state = 12345;
  state = state * 1103515245u + 12345u;
  return state >> 16;
}

static char model_letter(uint32_t line, uint32_t at) {
  return (char)('a' + (line * 7u + at) % 26u);
}

static uint32_t count_replayed_checking_text(const uint16_t* lengths,
                                             uint32_t written) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  uint32_t replayed = 0;
  uint64_t expected = 0;
  sc_events_start(&g_events, &cursor, 0);
  while(next(&cursor, &kind, &number) > 0) {
    CHECK(kind == SC_EVENT_LINE);
    CHECK(expected == 0 || number == expected);
    expected = number + 1;
    uint32_t line = (uint32_t)number - 1;
    const char* text = strstr(g_out, "\"text\":\"");
    CHECK(text != NULL);
    text += strlen("\"text\":\"");
    uint32_t kept = lengths[line] < SC_EVENTS_LINE_MAX - 1
                      ? lengths[line]
                      : SC_EVENTS_LINE_MAX - 1;
    for(uint32_t at = 0; at < kept; at++)
      CHECK(text[at] == model_letter(line, at));
    CHECK(strcmp(text + kept, "\"}\n\n") == 0);
    replayed++;
  }
  CHECK(expected == (uint64_t)written + 1);
  return replayed;
}

static void test_lines_of_any_length_replay_as_the_newest_without_a_gap(void) {
  static uint16_t lengths[MODEL_LINES];
  char text[MODEL_LINE_MAX + 1];
  sc_events_init(&g_events, 1);
  for(uint32_t line = 0; line < MODEL_LINES; line++) {
    bool is_a_short_stretch = line / 200 % 2 == 0;
    uint32_t most = is_a_short_stretch ? 60 : MODEL_LINE_MAX;
    uint32_t length = next_model_number() % (most + 1);
    lengths[line] = (uint16_t)length;
    for(uint32_t at = 0; at < length; at++) text[at] = model_letter(line, at);
    text[length] = 0;
    CHECK(sc_events_line(&g_events, 5, text) == line + 1);
    uint32_t replayed = count_replayed_checking_text(lengths, line + 1);
    CHECK(replayed <= SC_EVENTS_RING);
    bool has_64_short_lines =
      is_a_short_stretch && line % 200 >= SC_EVENTS_RING;
    if(has_64_short_lines) CHECK(replayed == SC_EVENTS_RING);
    if(line >= SC_EVENTS_RING)
      CHECK(replayed >= SC_EVENTS_TEXT_RING_BYTES / SC_EVENTS_LINE_MAX);
  }
}

static void test_a_longest_line_of_escapes_is_cut_and_fits(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_start(&g_events, &cursor, 0);
  char long_text[SC_EVENTS_LINE_MAX + 40];
  memset(long_text, '\n', sizeof long_text - 1);
  long_text[sizeof long_text - 1] = 0;
  sc_events_line(&g_events, 0, long_text);
  int32_t n = next(&cursor, &kind, &number);
  CHECK(n > 0 && n < SC_EVENTS_TEXT_MAX);
  CHECK(strcmp(g_out + n - 4, "\"}\n\n") == 0);
}

static void test_stop_ends_every_reader_after_a_wait(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_start(&g_events, &cursor, SC_EVENTS_FRESH);
  CHECK(sc_events_next(&g_events, &cursor, g_out, 20, &kind, &number) == 0);
  sc_events_stop(&g_events);
  CHECK(next(&cursor, &kind, &number) == -1);
  CHECK(sc_events_next(&g_events, &cursor, g_out, 20, &kind, &number) == -1);
}

static void test_a_changed_event_names_its_part(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_start(&g_events, &cursor, 0);
  CHECK(sc_events_changed(&g_events, SC_EVENTS_SETUP_MICROCODE) == 1);
  CHECK(sc_events_changed(&g_events, SC_EVENTS_API_UPDATE) == 2);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 1);
  CHECK(strcmp(g_out, "id: 1\nevent: changed\ndata: \"microcode\"\n\n") == 0);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 2);
  CHECK(strcmp(g_out, "id: 2\nevent: changed\ndata: \"update\"\n\n") == 0);
  CHECK(next(&cursor, &kind, &number) == 0);
}

static void test_a_burst_of_one_parts_changes_is_told_once_at_its_latest(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_start(&g_events, &cursor, 0);
  sc_events_changed(&g_events, SC_EVENTS_API_UPDATE);
  sc_events_changed(&g_events, SC_EVENTS_API_UPDATE);
  sc_events_queue(&g_events);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 2);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 3);
  CHECK(next(&cursor, &kind, &number) == 0);
}

static void test_a_fresh_reader_skips_past_changes_but_gets_the_next(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_changed(&g_events, SC_EVENTS_SETUP_MICROCODE);
  sc_events_queue(&g_events);
  sc_events_start(&g_events, &cursor, SC_EVENTS_FRESH);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 2);
  CHECK(next(&cursor, &kind, &number) == 0);
  sc_events_changed(&g_events, SC_EVENTS_SETUP_MICROCODE);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 3);
}

static void test_a_resume_replays_the_changes_after_its_id(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_changed(&g_events, SC_EVENTS_SETUP_MICROCODE);
  sc_events_changed(&g_events, SC_EVENTS_API_UPDATE);
  sc_events_changed(&g_events, SC_EVENTS_SETUP_MICROCODE);
  sc_events_start(&g_events, &cursor, 1);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 2);
  CHECK(strcmp(g_out, "id: 2\nevent: changed\ndata: \"update\"\n\n") == 0);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 3);
  CHECK(next(&cursor, &kind, &number) == 0);
}

int main(void) {
  test_texts_in_number_order_and_a_newer_queue_event_replaces();
  test_fresh_gets_latest_then_new_lines_resume_after_since();
  test_ring_drops_its_oldest_lines();
  test_lines_of_any_length_replay_as_the_newest_without_a_gap();
  test_a_longest_line_of_escapes_is_cut_and_fits();
  test_stop_ends_every_reader_after_a_wait();
  test_a_changed_event_names_its_part();
  test_a_burst_of_one_parts_changes_is_told_once_at_its_latest();
  test_a_fresh_reader_skips_past_changes_but_gets_the_next();
  test_a_resume_replays_the_changes_after_its_id();
  return TEST_DONE();
}
