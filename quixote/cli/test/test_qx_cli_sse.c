/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_cli_sse.h"
#include "test/ftest.h"

#define EVENTS_KEPT 8
#define EVENT_TEXT_BYTES 256

typedef struct seen_event {
  char id[QX_CLI_SSE_ID_BYTES];
  char name[QX_CLI_SSE_NAME_BYTES];
  char data[EVENT_TEXT_BYTES];
} seen_event;

typedef struct seen_events {
  seen_event events[EVENTS_KEPT];
  int32_t count;
} seen_events;

static int32_t keep_event(void* context, const qx_cli_sse_event* event,
                          ft_err* error) {
  (void)error;
  seen_events* seen = context;
  CHECK(seen->count < EVENTS_KEPT);
  CHECK(strlen(event->data) == event->data_length);
  seen_event* kept = &seen->events[seen->count++];
  strcpy(kept->id, event->id);
  strcpy(kept->name, event->name);
  CHECK(event->data_length < sizeof kept->data);
  strcpy(kept->data, event->data);
  return 0;
}

static void read_in_pieces(const char* stream, size_t piece_bytes,
                           seen_events* seen) {
  memset(seen, 0, sizeof *seen);
  qx_cli_sse_reader reader;
  qx_cli_sse_reader_begin(&reader, keep_event, seen);
  size_t length = strlen(stream);
  for(size_t at = 0; at < length; at += piece_bytes) {
    size_t piece = length - at < piece_bytes ? length - at : piece_bytes;
    ft_err error = {""};
    CHECK(qx_cli_sse_reader_feed(&reader, (const uint8_t*)stream + at, piece,
                                 &error) == 0);
  }
  qx_cli_sse_reader_end(&reader);
}

static void check_event(const seen_event* event, const char* id,
                        const char* name, const char* data) {
  CHECK(strcmp(event->id, id) == 0);
  CHECK(strcmp(event->name, name) == 0);
  CHECK(strcmp(event->data, data) == 0);
}

static void test_the_scanners_events_read_alike_at_every_split(void) {
  const char* stream =
    "id: 7\nevent: queue\ndata: {\"rev\":7,\"tasks\":[]}\n\n"
    ": keepalive\n\n"
    "id: 8\nevent: session\ndata: {\"has_controller\":true}\n\n"
    "id: 9\nevent: line\ndata: {\"id\":1,\"text\":\"progress lines 50/5453\"}"
    "\n\n";
  for(size_t piece_bytes = 1; piece_bytes <= strlen(stream); piece_bytes++) {
    seen_events seen;
    read_in_pieces(stream, piece_bytes, &seen);
    CHECK(seen.count == 3);
    check_event(&seen.events[0], "7", "queue", "{\"rev\":7,\"tasks\":[]}");
    check_event(&seen.events[1], "8", "session", "{\"has_controller\":true}");
    check_event(&seen.events[2], "9", "line",
                "{\"id\":1,\"text\":\"progress lines 50/5453\"}");
  }
}

static void test_every_line_end_and_a_split_crlf_end_lines(void) {
  const char* stream =
    "event: a\r\ndata: one\r\n\r\nevent:b\rdata:two\r\rdata\ndata: x\n\n";
  for(size_t piece_bytes = 1; piece_bytes <= strlen(stream); piece_bytes++) {
    seen_events seen;
    read_in_pieces(stream, piece_bytes, &seen);
    CHECK(seen.count == 3);
    check_event(&seen.events[0], "", "a", "one");
    check_event(&seen.events[1], "", "b", "two");
    check_event(&seen.events[2], "", "message", "\nx");
  }
}

static void test_data_lines_join_and_the_id_carries_on(void) {
  seen_events seen;
  read_in_pieces(
    "id: 3\ndata: first\ndata:  second\nretry: 10\nunknown: y\n\n"
    "event: changed\n\n"
    "data: \"microcode\"\nevent: changed\n\n",
    5, &seen);
  CHECK(seen.count == 2);
  check_event(&seen.events[0], "3", "message", "first\n second");
  check_event(&seen.events[1], "3", "changed", "\"microcode\"");
}

static int32_t refuse_event(void* context, const qx_cli_sse_event* event,
                            ft_err* error) {
  (void)context;
  (void)event;
  return ft_fail(error, "refused by the reader");
}

static void test_a_refused_event_and_a_runaway_line_fail(void) {
  qx_cli_sse_reader reader;
  qx_cli_sse_reader_begin(&reader, refuse_event, NULL);
  ft_err error = {""};
  const char* stream = "data: x\n\n";
  CHECK(qx_cli_sse_reader_feed(&reader, (const uint8_t*)stream, strlen(stream),
                               &error) == -1);
  CHECK(strcmp(error.message, "refused by the reader") == 0);
  qx_cli_sse_reader_end(&reader);
  qx_cli_sse_reader_begin(&reader, refuse_event, NULL);
  size_t runaway = QX_CLI_SSE_LINE_BYTES_MAX / 4 + 1;
  uint8_t* letters = malloc(runaway);
  CHECK(letters != NULL);
  memset(letters, 'a', runaway);
  int32_t result = 0;
  for(int32_t pass = 0; pass < 4 && result == 0; pass++) {
    result = qx_cli_sse_reader_feed(&reader, letters, runaway, &error);
  }
  CHECK(result == -1);
  CHECK(strstr(error.message, "an event over") != NULL);
  free(letters);
  qx_cli_sse_reader_end(&reader);
  qx_cli_sse_reader_begin(&reader, refuse_event, NULL);
  const char* long_name =
    "event: "
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n";
  CHECK(qx_cli_sse_reader_feed(&reader, (const uint8_t*)long_name,
                               strlen(long_name), &error) == -1);
  CHECK(strstr(error.message, "an event name over") != NULL);
  qx_cli_sse_reader_end(&reader);
}

int main(void) {
  test_the_scanners_events_read_alike_at_every_split();
  test_every_line_end_and_a_split_crlf_end_lines();
  test_data_lines_join_and_the_id_carries_on();
  test_a_refused_event_and_a_runaway_line_fail();
  return TEST_DONE();
}
