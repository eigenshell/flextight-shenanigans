/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_events: each event's text (pinned), the events merged by number, a
 * queue or session event replacing the one before, a fresh reader's
 * latest queue and session then lines from now, a resume from since, the
 * ring dropping its oldest line, a line escaped and cut, no wait at 0,
 * stop, and a part's change (one per part, from now for a fresh
 * reader). */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_events.h"
#include "test/ftest.h"

static sc_events g_events;
static char g_out[SC_EVENTS_TEXT_MAX];

/* the cursor's next event's text (no wait); its kind and number */
static int32_t next(sc_events_cursor* cursor, sc_event_kind* kind,
                    uint64_t* number) {
  return sc_events_next(&g_events, cursor, g_out, 0, kind, number);
}

static void test_texts(void) {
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
  /* pinned, in number order */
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
  /* nothing more, and no wait */
  CHECK(next(&cursor, &kind, &number) == 0 && g_out[0] == 0);
  /* a newer queue event replaces the one before: one queue event */
  CHECK(sc_events_queue(&g_events) == 4);
  CHECK(sc_events_queue(&g_events) == 5);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 5);
  CHECK(next(&cursor, &kind, &number) == 0);
}

static void test_fresh_and_resume(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_line(&g_events, 0, "old");
  sc_events_queue(&g_events);
  sc_events_session(&g_events, false, 0);
  /* fresh: the latest queue and session, then lines from now (not
   * "old") */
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
  /* past the top (a number from before a restart): as fresh */
  sc_events_start(&g_events, &cursor, 99);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 2);
  /* a resume: only what came after since */
  sc_events_start(&g_events, &cursor, 3);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 4);
  CHECK(next(&cursor, &kind, &number) == 0);
}

static void test_ring(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  char text[16];
  sc_events_init(&g_events, 1);
  for(int i = 1; i <= SC_EVENTS_RING + 3; i++) {
    snprintf(text, sizeof text, "l%d", i);
    sc_events_line(&g_events, 0, text);
  }
  /* the oldest three are gone: a reader from 0 starts at the fourth */
  sc_events_start(&g_events, &cursor, 0);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 4);
  uint32_t lines = 1;
  uint64_t last = number;
  while(next(&cursor, &kind, &number) > 0) {
    lines++;
    last = number;
  }
  CHECK(lines == SC_EVENTS_RING && last == SC_EVENTS_RING + 3);
  /* a line at its longest, all escapes: cut, and it fits */
  char long_text[SC_EVENTS_LINE_MAX + 40];
  memset(long_text, '\n', sizeof long_text - 1);
  long_text[sizeof long_text - 1] = 0;
  sc_events_line(&g_events, 0, long_text);
  int32_t n = next(&cursor, &kind, &number);
  CHECK(n > 0 && n < SC_EVENTS_TEXT_MAX);
  CHECK(strcmp(g_out + n - 4, "\"}\n\n") == 0);
}

static void test_stop(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_start(&g_events, &cursor, SC_EVENTS_FRESH);
  /* a short wait with nothing: 0 */
  CHECK(sc_events_next(&g_events, &cursor, g_out, 20, &kind, &number) == 0);
  sc_events_stop(&g_events);
  CHECK(next(&cursor, &kind, &number) == -1);
  CHECK(sc_events_next(&g_events, &cursor, g_out, 20, &kind, &number) == -1);
}

static void test_changed(void) {
  sc_events_cursor cursor;
  sc_event_kind kind;
  uint64_t number;
  sc_events_init(&g_events, 1);
  sc_events_start(&g_events, &cursor, 0);
  CHECK(sc_events_changed(&g_events, SC_EVENTS_MICROCODE) == 1);
  CHECK(sc_events_changed(&g_events, SC_EVENTS_UPDATE) == 2);
  /* pinned: the part's name is the data */
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 1);
  CHECK(strcmp(g_out, "id: 1\nevent: changed\ndata: \"microcode\"\n\n") == 0);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 2);
  CHECK(strcmp(g_out, "id: 2\nevent: changed\ndata: \"update\"\n\n") == 0);
  CHECK(next(&cursor, &kind, &number) == 0);
  /* a burst of one part's changes: told once, its latest */
  sc_events_changed(&g_events, SC_EVENTS_UPDATE);
  sc_events_changed(&g_events, SC_EVENTS_UPDATE);
  sc_events_queue(&g_events);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 4);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 5);
  CHECK(next(&cursor, &kind, &number) == 0);
  /* fresh: the past changes are not its (the page asks on open), the
   * next one is */
  sc_events_start(&g_events, &cursor, SC_EVENTS_FRESH);
  CHECK(
    next(&cursor, &kind, &number) > 0 && kind == SC_EVENT_QUEUE && number == 5);
  CHECK(next(&cursor, &kind, &number) == 0);
  sc_events_changed(&g_events, SC_EVENTS_MICROCODE);
  CHECK(next(&cursor, &kind, &number) > 0 &&
        kind == SC_EVENT_CHANGED &&
        number == 6);
  /* a resume from 3: the update's change at 4 and what came after */
  sc_events_start(&g_events, &cursor, 3);
  CHECK(next(&cursor, &kind, &number) > 0 && number == 4);
}

int main(void) {
  test_texts();
  test_fresh_and_resume();
  test_ring();
  test_stop();
  test_changed();
  return TEST_DONE();
}
