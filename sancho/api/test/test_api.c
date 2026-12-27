/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_focus.h"
#include "sc_api.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "test/ftest.h"

static sc_api_reply g_reply;
static char g_out[4096];

static int32_t pull_all(char* got, size_t capacity, int* pulls) {
  size_t length = 0;
  int32_t n;
  *pulls = 0;
  while((n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out)) > 0) {
    CHECK(length + (size_t)n < capacity);
    memcpy(got + length, g_out, (size_t)n);
    length += (size_t)n;
    (*pulls)++;
  }
  got[length] = 0;
  return n;
}

static void test_a_fixed_reply_goes_whole_with_its_head_in_one_pull(void) {
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_json(&g_reply, 200, "{\"token\":\"%s\",\"epoch\":%d}", "ab", 3);
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  const char* want =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Content-Length: 24\r\nCache-Control: no-store\r\n"
    "Connection: keep-alive\r\n\r\n{\"token\":\"ab\",\"epoch\":3}";
  CHECK(n == (int32_t)strlen(want) && memcmp(g_out, want, (size_t)n) == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);
}

static void test_an_error_is_escaped_and_a_closing_request_closes(void) {
  g_reply.head.is_keep_alive = false;
  sc_api_reply_error(&g_reply, 409, "say \"no\"\n");
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  CHECK(n > 0);
  g_out[n] = 0;
  CHECK(strstr(g_out, "HTTP/1.1 409 Conflict\r\n") == g_out);
  CHECK(strstr(g_out, "Connection: close\r\n") != NULL);
  CHECK(strstr(g_out, "\r\n\r\n{\"error\":\"say \\\"no\\\"\\u000a\"}") != NULL);
}

static void test_a_fixed_body_too_long_is_a_500(void) {
  static char big[SC_API_FIXED_MAX + 1];
  memset(big, 'x', sizeof big);
  sc_api_reply_bytes(&g_reply, 200, "text/plain", NULL, big, sizeof big);
  CHECK(g_reply.head.code == 500);
}

static void test_json_too_long_is_a_500(void) {
  static char big[SC_API_FIXED_MAX + 1];
  memset(big, 'x', sizeof big - 1);
  big[sizeof big - 1] = 0;
  sc_api_reply_json(&g_reply, 200, "\"%s\"", big);
  CHECK(g_reply.head.code == 500);
}

static void test_a_long_error_is_cut_and_stays_json(void) {
  static char big[SC_API_FIXED_MAX + 1];
  memset(big, 'x', sizeof big - 1);
  big[sizeof big - 1] = 0;
  sc_api_reply_error(&g_reply, 400, big);
  CHECK(g_reply.fixed_length < SC_API_FIXED_MAX);
  CHECK(memcmp(g_reply.fixed, "{\"error\":\"", 10) == 0);
  CHECK(memcmp(g_reply.fixed + g_reply.fixed_length - 2, "\"}", 2) == 0);
  memset(big, '\n', sizeof big - 1);
  sc_api_reply_error(&g_reply, 400, big);
  CHECK(g_reply.head.code == 400 &&
        memcmp(g_reply.fixed + g_reply.fixed_length - 2, "\"}", 2) == 0);
}

static void test_a_redirect_too_long_is_a_400(void) {
  static char far[SC_API_FIXED_MAX + 1];
  memset(far, 'a', sizeof far - 1);
  far[sizeof far - 1] = 0;
  sc_api_reply_redirect(&g_reply, far);
  CHECK(g_reply.head.code == 400);
}

static void test_an_etag_longer_than_the_reply_room_is_cut(void) {
  static char long_etag[sizeof g_reply.etag + 10];
  memset(long_etag, 'e', sizeof long_etag - 1);
  long_etag[sizeof long_etag - 1] = 0;
  sc_api_reply_not_modified(&g_reply, "no-cache", long_etag);
  CHECK(strlen(g_reply.head.etag) == sizeof g_reply.etag - 1);
}

static void test_a_state_over_state_max_gets_no_room(void) {
  CHECK(sc_api_reply_state(&g_reply, SC_API_STATE_MAX + 1) == NULL);
  CHECK(sc_api_reply_state(&g_reply, SC_API_STATE_MAX) != NULL);
}

static void test_a_redirect_has_a_location_and_no_body(void) {
  g_reply.head.is_keep_alive = false;
  sc_api_reply_redirect(&g_reply, "https://scanner.local/a?b");
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  g_out[n] = 0;
  CHECK(strstr(g_out, "HTTP/1.1 302 Found\r\n") == g_out);
  CHECK(strstr(g_out, "Location: https://scanner.local/a?b\r\n") != NULL);
  CHECK(strstr(g_out, "Content-Length: 0\r\n") != NULL);
  CHECK(strcmp(g_out + n - 4, "\r\n\r\n") == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);
}

static void test_not_modified_has_no_length_and_keeps_the_connection(void) {
  g_reply.head.is_keep_alive = true;
  sc_api_reply_not_modified(&g_reply, "no-cache", "\"1-2\"");
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  g_out[n] = 0;
  CHECK(strstr(g_out, "HTTP/1.1 304 Not Modified\r\n") == g_out);
  CHECK(strstr(g_out, "ETag: \"1-2\"\r\n") != NULL);
  CHECK(strstr(g_out, "Content-Length") == NULL);
  CHECK(strstr(g_out, "Connection: keep-alive\r\n") != NULL);
  CHECK(strcmp(g_out + n - 4, "\r\n\r\n") == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);
}

#define PIECE_BYTES 2000

typedef struct pieces {
  int next, count, failing_piece, end_calls;
} pieces;

static int32_t next_piece(void* state, char* out, size_t capacity) {
  pieces* p = state;
  CHECK(capacity >= SC_API_PIECE_MAX);
  if(p->next == p->failing_piece) return -1;
  if(p->next == p->count) return 0;
  memset(out, '0' + p->next, PIECE_BYTES);
  p->next++;
  return PIECE_BYTES;
}

static void end_pieces(void* state) { ((pieces*)state)->end_calls++; }

static void test_pieces_several_to_a_pull_while_a_whole_one_fits(void) {
  static char got[16384];
  int pulls;
  pieces p = {0, 3, -1, 0};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_pieces(&g_reply, 200, "application/json", "no-store", 6000,
                      next_piece, end_pieces, &p);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  char* body = strstr(got, "\r\n\r\n") + 4;
  CHECK(strstr(got, "Content-Length: 6000\r\n") != NULL);
  CHECK(strstr(got, "Connection: keep-alive\r\n") != NULL);
  CHECK(strlen(body) == 6000 &&
        body[0] == '0' &&
        body[2000] == '1' &&
        body[5999] == '2');
  CHECK(pulls == 3);
  CHECK(p.end_calls == 1);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_DONE);
  CHECK(p.end_calls == 1);
}

static void test_a_failing_piece_fails_the_pull_and_ends_the_state(void) {
  pieces r = {0, 3, 1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &r);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) > 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_FAILED);
  CHECK(r.end_calls == 1);
}

static void test_a_body_short_of_or_past_its_length_fails(void) {
  static char got[16384];
  int pulls;
  pieces s = {0, 2, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &s);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_FAILED &&
        s.end_calls == 1);
  pieces t = {0, 3, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 5000, next_piece,
                      end_pieces, &t);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_FAILED &&
        t.end_calls == 1);
}

static void test_a_replaced_or_dropped_reply_ends_its_state_once(void) {
  pieces u = {0, 3, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &u);
  sc_api_reply_error(&g_reply, 500, "no");
  CHECK(u.end_calls == 1);
  pieces v = {0, 3, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, 6000, next_piece,
                      end_pieces, &v);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) > 0);
  sc_api_reply_end(&g_reply);
  sc_api_reply_end(&g_reply);
  CHECK(v.end_calls == 1);
}

static void test_chunked_framing(void) {
  static char got[16384];
  int pulls;
  pieces p = {0, 2, -1, 0};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_pieces(&g_reply, 200, "application/json", "no-store",
                      SC_HTTP_NO_LENGTH, next_piece, end_pieces, &p);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  const char* head =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Cache-Control: no-store\r\nTransfer-Encoding: chunked\r\n"
    "Connection: keep-alive\r\n\r\n7d0\r\n";
  CHECK(strncmp(got, head, strlen(head)) == 0);
  char* at = got + strlen(head);
  CHECK(at[0] == '0' && at[1999] == '0');
  CHECK(strncmp(at + 2000, "\r\n7d0\r\n", 7) == 0);
  CHECK(at[2007] == '1' && at[4006] == '1');
  CHECK(strcmp(at + 4007, "\r\n0\r\n\r\n") == 0);
  CHECK(p.end_calls == 1);
}

static void test_an_empty_chunked_body_is_only_the_last_chunk(void) {
  static char got[16384];
  int pulls;
  pieces q = {0, 0, -1, 0};
  sc_api_reply_pieces(&g_reply, 200, "text/plain", NULL, SC_HTTP_NO_LENGTH,
                      next_piece, end_pieces, &q);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  CHECK(strcmp(strstr(got, "\r\n\r\n") + 4, "0\r\n\r\n") == 0 && pulls == 1);
}

static int g_released;
static void release(void* bytes) {
  CHECK(strcmp(bytes, "held") == 0);
  g_released++;
}

static void test_owned_memory_released_once_sent(void) {
  static char got[16384];
  static char text[] = "held";
  int pulls;
  memset(&g_reply, 0, sizeof g_reply);
  sc_api_reply_owned(&g_reply, 200, "text/plain", NULL, text, 4, release);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  CHECK(strcmp(strstr(got, "\r\n\r\n") + 4, "held") == 0);
  CHECK(strstr(got, "Content-Length: 4\r\n") != NULL);
  CHECK(g_released == 1);
}

static void test_owned_memory_replaced_unsent_is_released_all_the_same(void) {
  static char text[] = "held";
  sc_api_reply_owned(&g_reply, 200, "text/plain", NULL, text, 4, release);
  sc_api_reply_json(&g_reply, 200, "{}");
  CHECK(g_released == 2);
}

static void test_borrowed_memory_is_sent_and_never_released(void) {
  static char got[16384];
  static const char text[] = "lent";
  int pulls;
  int released_before = g_released;
  sc_api_reply_borrowed(&g_reply, 200, "text/plain", NULL, text, 4);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  CHECK(strcmp(strstr(got, "\r\n\r\n") + 4, "lent") == 0);
  sc_api_reply_borrowed(&g_reply, 200, "text/plain", NULL, text, 4);
  sc_api_reply_json(&g_reply, 200, "{}");
  CHECK(g_released == released_before);
}

#define SMALL_OUT_BYTES 256
#define BORROWED_BODY_BYTES 4568

static void test_a_borrowed_body_goes_out_through_a_small_buffer(void) {
  static char body[BORROWED_BODY_BYTES];
  static char got[BORROWED_BODY_BYTES + SMALL_OUT_BYTES];
  char small_out[SMALL_OUT_BYTES];
  for(size_t at = 0; at < sizeof body; at++) body[at] = (char)('a' + at % 26);
  sc_api_reply_borrowed(&g_reply, 200, "text/html", "no-store", body,
                        sizeof body);
  g_reply.head.encoding = "gzip";
  size_t length = 0;
  int pulls = 0;
  int32_t n;
  while((n = sc_api_reply_pull(&g_reply, small_out, sizeof small_out)) > 0) {
    CHECK((size_t)n <= sizeof small_out);
    CHECK(length + (size_t)n <= sizeof got);
    memcpy(got + length, small_out, (size_t)n);
    length += (size_t)n;
    pulls++;
  }
  CHECK(n == SC_API_PULL_DONE);
  CHECK(pulls > (int)(sizeof body / sizeof small_out));
  const char* end_of_head = strstr(got, "\r\n\r\n");
  CHECK(end_of_head != NULL);
  const char* length_line = strstr(got, "Content-Length: 4568\r\n");
  CHECK(length_line != NULL && length_line < end_of_head);
  const char* encoding_line = strstr(got, "Content-Encoding: gzip\r\n");
  CHECK(encoding_line != NULL && encoding_line < end_of_head);
  const char* sent_body = end_of_head + strlen("\r\n\r\n");
  CHECK((size_t)(got + length - sent_body) == sizeof body);
  CHECK(memcmp(sent_body, body, sizeof body) == 0);
}

static int32_t g_stream_next;

static int32_t next_bytes(void* state, char* out, size_t capacity) {
  (void)state;
  (void)capacity;
  if(g_stream_next > 0) memset(out, 'e', (size_t)g_stream_next);
  return g_stream_next;
}

static void test_a_stream_sends_its_head_alone_and_closes(void) {
  pieces ended = {0, 0, -1, 0};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  sc_api_reply_stream(&g_reply, 200, "text/event-stream", "no-store",
                      next_bytes, end_pieces, &ended);
  g_stream_next = 0;
  int32_t n = sc_api_reply_pull(&g_reply, g_out, sizeof g_out);
  g_out[n] = 0;
  CHECK(strstr(g_out, "Content-Type: text/event-stream\r\n") != NULL);
  CHECK(strstr(g_out, "Content-Length") == NULL);
  CHECK(strstr(g_out, "Transfer-Encoding") == NULL);
  CHECK(strstr(g_out, "Connection: close\r\n") != NULL);
  CHECK(strcmp(g_out + n - 4, "\r\n\r\n") == 0);
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) ==
        SC_API_PULL_NOTHING);
  g_stream_next = 10;
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == 10);
  CHECK(ended.end_calls == 0);
  g_stream_next = -1;
  CHECK(sc_api_reply_pull(&g_reply, g_out, sizeof g_out) == SC_API_PULL_FAILED);
  CHECK(ended.end_calls == 1);
}

static void unchunk(const char* got, char* out) {
  const char* at = strstr(got, "\r\n\r\n") + 4;
  size_t length = 0;
  for(;;) {
    unsigned size = 0;
    CHECK(sscanf(at, "%x", &size) == 1);
    at = strstr(at, "\r\n") + 2;
    if(size == 0) break;
    memcpy(out + length, at, size);
    length += size;
    at += size + 2;
  }
  out[length] = 0;
}

static sc_task make_task(const char* name) {
  sc_task task;
  memset(&task, 0, sizeof task);
  snprintf(task.strip_label, sizeof task.strip_label, "a");
  snprintf(task.name, sizeof task.name, "%s", name);
  task.kind = SC_TASK_SCAN;
  task.window.x_um = 1200;
  task.window.y_um = 38500;
  task.window.w_um = 24600;
  task.window.h_um = 37000;
  task.window.ppi = 3200;
  task.window.bin = 1;
  task.focus.form = SC_FOCUS_OFFSET;
  task.focus.offset_from_curve_steps = -1180;
  snprintf(task.frames, sizeof task.frames, "3,4");
  snprintf(task.holder, sizeof task.holder, "24x217");
  return task;
}

static void test_snapshot_rendered_live_from_the_queue(void) {
  static sc_queue queue;
  static sc_ledger ledger;
  static char got[16384], body[16384];
  sc_queue_config config;
  char reason[SC_REASON_TEXT_BYTES];
  uint32_t id;
  int pulls;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &ledger;
  sc_ledger_init(&ledger, 7);
  sc_queue_init(&queue, &config);

  memset(&g_reply, 0, sizeof g_reply);
  sc_api_reply_snapshot(&g_reply, &queue, 3, 7);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  unchunk(got, body);
  CHECK(strcmp(body,
               "{\"rev\":3,\"boot\":7,\"is_park_failed\":false,"
               "\"tasks\":[]}") == 0);
  sc_task a = make_task("w01"), b = make_task("w02");
  CHECK(sc_queue_add(&queue, &a, &id, reason) == SC_ADD_QUEUED && id == 1);
  CHECK(sc_queue_add(&queue, &b, &id, reason) == SC_ADD_QUEUED && id == 2);
  sc_api_reply_snapshot(&g_reply, &queue, 5, 7);
  CHECK(pull_all(got, sizeof got, &pulls) == SC_API_PULL_DONE);
  unchunk(got, body);
  CHECK(strncmp(body,
                "{\"rev\":5,\"boot\":7,\"is_park_failed\":false,"
                "\"tasks\":[{\"id\":1,\"strip\":\"a\",",
                strlen("{\"rev\":5,\"boot\":7,\"is_park_failed\":false,"
                       "\"tasks\":[{\"id\":1,\"strip\":\"a\",")) == 0);
  CHECK(strstr(body, "\"name\":\"w01\"") != NULL);
  CHECK(strstr(body, "},{\"id\":2,") != NULL);
  CHECK(strcmp(body + strlen(body) - 2, "]}") == 0);
  sc_api_snapshot snapshot;
  char piece[SC_API_PIECE_MAX];
  sc_api_begin_snapshot(&snapshot, &queue, 6, 7);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) > 0);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) > 0);
  CHECK(strncmp(piece, "{\"id\":1,", 8) == 0);
  CHECK(sc_queue_delete(&queue, 2) == SC_DELETE_DROPPED);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) == 2 &&
        strcmp(piece, "]}") == 0);
  CHECK(sc_api_next_snapshot(&snapshot, piece, sizeof piece) == 0);
  sc_api_begin_snapshot(&snapshot, &queue, 6, 7);
  CHECK(sc_api_next_snapshot(&snapshot, piece, 100) == -1);
  sc_queue_destroy(&queue);
  sc_ledger_destroy(&ledger);
}

static uint32_t g_now_ms;
static char g_log[512];
static char g_stored_name[32];
static char g_stored[256];
static int g_checks;

static uint32_t fake_now(void* context) {
  (void)context;
  return g_now_ms;
}

static int32_t fake_random(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  for(size_t i = 0; i < n; i++) bytes[i] = (uint8_t)(0xa0 + i);
  return 0;
}

static void fake_log(void* context, const char* line) {
  (void)context;
  snprintf(g_log, sizeof g_log, "%s", line);
}

static int32_t fake_store(void* context, const char* name, const char* bytes,
                          size_t n) {
  (void)context;
  snprintf(g_stored_name, sizeof g_stored_name, "%s", name);
  snprintf(g_stored, sizeof g_stored, "%.*s", (int)n, bytes);
  return 0;
}

static void fake_record(void* context, sc_api_reply* reply, const char* name) {
  (void)context;
  sc_api_reply_bytes(reply, 200, "text/plain", "no-store", name, strlen(name));
}

static void fake_page(void* context, sc_api_reply* reply, const char* name,
                      const char* if_none_match) {
  (void)context;
  if(strcmp(if_none_match, "\"1\"") == 0) {
    sc_api_reply_not_modified(reply, "no-cache", "\"1\"");
    return;
  }
  sc_api_reply_bytes(reply, 200, "text/html", "no-cache", name, strlen(name));
  sc_api_reply_set_etag(reply, "\"1\"");
}

static int32_t fake_check(void* context, const char* name, const char* text,
                          size_t n, char* reason) {
  (void)context;
  (void)name;
  g_checks++;
  if(n == 3 && memcmp(text, "bad", 3) == 0) {
    snprintf(reason, SC_API_REASON_MAX, "line 1: not a lens");
    return -1;
  }
  return 0;
}

static char g_last_file_stored[32];
static int g_files_stored;
static void note_the_file_stored(void* context, const char* name) {
  (void)context;
  g_files_stored++;
  snprintf(g_last_file_stored, sizeof g_last_file_stored, "%s", name);
}

static int g_gone;
static void fake_gone(void* context) {
  (void)context;
  g_gone++;
}

static int32_t keep_nothing(void* context, const char* text, size_t length) {
  (void)context;
  (void)text;
  (void)length;
  return 0;
}

static const sc_platform FAKE = {
  .now_ms = fake_now,
  .random = fake_random,
  .log = fake_log,
  .store_write_atomically = fake_store,
  .reply_record_no_store_or_404 = fake_record,
  .reply_page_or_404 = fake_page,
};

static sc_api g_api;
static sc_queue g_api_queue;
static sc_ledger g_api_ledger;
static sc_focusmap g_api_focusmap;
static sc_events g_api_events;
static char g_got[16384];
static const char* g_last_event_id = "";

static sc_data g_api_data;

static sc_api_config make_config(uint32_t alive_ms) {
  sc_api_config config;
  memset(&config, 0, sizeof config);
  config.queue = &g_api_queue;
  config.ledger = &g_api_ledger;
  config.focusmap = &g_api_focusmap;
  config.events = &g_api_events;
  config.platform = &FAKE;
  config.controller_alive_ms = alive_ms;
  config.version = "1.2.3";
  config.check_file = fake_check;
  config.after_storing_file_or_null = note_the_file_stored;
  config.data_ring = &g_api_data;
  config.data_socket_ping_ms = 1000;
  config.on_no_page_alive_or_null = fake_gone;
  return config;
}

static sc_api_route_result route(const char* method, const char* target,
                                 const char* token, const char* body,
                                 bool is_websocket) {
  char path[256];
  const char* query = strchr(target, '?');
  size_t path_length =
    query != NULL ? (size_t)(query - target) : strlen(target);
  snprintf(path, sizeof path, "%.*s", (int)path_length, target);
  sc_api_request request = {method,       path, query != NULL ? query + 1 : "",
                            token,        "",   g_last_event_id,
                            is_websocket, body, strlen(body)};
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
  g_got[0] = 0;
  sc_api_route_result result = sc_api_route(&g_api, &request, &g_reply);
  if(result != SC_API_REPLIED) return result;
  int pulls;
  CHECK(pull_all(g_got, sizeof g_got, &pulls) == SC_API_PULL_DONE);
  if(strstr(g_got, "Transfer-Encoding: chunked") != NULL) {
    static char text[16384];
    unchunk(g_got, text);
    char* at = strstr(g_got, "\r\n\r\n") + 4;
    snprintf(at, sizeof g_got - (size_t)(at - g_got), "%s", text);
  }
  return result;
}

static int code(void) {
  int status = 0;
  sscanf(g_got, "HTTP/1.1 %d", &status);
  return status;
}

static const char* body(void) { return strstr(g_got, "\r\n\r\n") + 4; }

static const char TASK_JSON[] =
  "{\"strip\":\"a\",\"kind\":\"scan\",\"name\":\"w01\","
  "\"window\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":1000,\"ppi\":1000,"
  "\"bin\":0},\"focus\":{\"offset\":0},\"frames\":[3,4],\"then\":\"home\","
  "\"holder\":\"24x217\"}";

static void test_routes(void) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_data_init(&g_api_data);
  sc_api_config api = make_config(1000);
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);
  CHECK(sc_events_top(&g_api_events) == 1);

  CHECK(route("GET", "/", "", "", false) == SC_API_REPLIED && code() == 200);
  CHECK(strcmp(body(), "index.html") == 0 &&
        strstr(g_got, "ETag: \"1\"\r\n") != NULL);
  route("GET", "/app.js", "", "", false);
  CHECK(strcmp(body(), "app.js") == 0);
  route("POST", "/", "", "", false);
  CHECK(code() == 405);
  route("GET", "/nope/x", "", "", false);
  CHECK(code() == 404);

  route("GET", "/api/status", "", "", false);
  CHECK(code() == 200 && strcmp(body(), "{\"version\":\"1.2.3\"}") == 0);
  route("GET", "/api/wedge.txt", "", "", false);
  CHECK(code() == 200 && strcmp(body(), "wedge.txt") == 0);
  route("PUT", "/api/wedge.txt", "", "x", false);
  CHECK(code() == 401);
  route("POST", "/api/tasks", "", TASK_JSON, false);
  CHECK(code() == 401);

  route("POST", "/api/session", "", "", false);
  CHECK(code() == 200);
  CHECK(strcmp(body(),
               "{\"token\":\"a0a1a2a3a4a5a6a7a8a9aaabacadaeaf\","
               "\"epoch\":1}") == 0);
  CHECK(sc_events_top(&g_api_events) == 2);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  route("POST", "/api/session", "", "", false);
  CHECK(code() == 409 && strstr(body(), "held") != NULL);
  route("POST", "/api/tasks", "beef", TASK_JSON, false);
  CHECK(code() == 403);

  route("POST", "/api/tasks", token, TASK_JSON, false);
  CHECK(code() == 202 && strcmp(body(), "{\"id\":1}") == 0);
  route("GET", "/api/tasks", "", "", false);
  CHECK(code() == 200 && strstr(body(), "\"name\":\"w01\"") != NULL);
  CHECK(strncmp(body(), "{\"rev\":2,\"boot\":7,", 18) == 0);
  route("POST", "/api/tasks", token, "{", false);
  CHECK(code() == 422);
  route("PUT", "/api/tasks/1/focus", token, "{\"offset\":3}", false);
  CHECK(code() == 409);
  route("PUT", "/api/tasks/x/focus", token, "{}", false);
  CHECK(code() == 404);
  route("DELETE", "/api/tasks", token, "", false);
  CHECK(code() == 422);

  CHECK(route("GET", "/api/tasks/events", "", "", false) == SC_API_EVENTS);
  CHECK(route("GET", "/api/data", "", "", true) == SC_API_DATA);
  CHECK(route("GET", "/api/data", "", "", false) == SC_API_REPLIED &&
        code() == 400);

  route("PUT", "/api/focus.txt", token, "bad", false);
  CHECK(code() == 422 && strstr(body(), "not a lens") != NULL);
  CHECK(g_stored_name[0] == 0);
  CHECK(g_files_stored == 0);
  route("PUT", "/api/focus.txt", token, "film = 1", false);
  CHECK(code() == 200 &&
        g_files_stored == 1 &&
        strcmp(g_last_file_stored, "focus.txt") == 0);
  route("PUT", "/api/dmax.txt", token, "1 2", false);
  CHECK(code() == 200 &&
        strcmp(g_stored_name, "dmax.txt") == 0 &&
        strcmp(g_stored, "1 2") == 0 &&
        g_checks == 3 &&
        g_files_stored == 2 &&
        strcmp(g_last_file_stored, "dmax.txt") == 0);
  route("PUT", "/api/faulty.txt", token, "", false);
  CHECK(code() == 200 &&
        strcmp(g_stored_name, "faulty.txt") == 0 &&
        strcmp(g_stored, "") == 0 &&
        g_checks == 4 &&
        strcmp(g_last_file_stored, "faulty.txt") == 0);
  route("GET", "/api/focus.txt", token, "", false);
  CHECK(code() == 200 && strcmp(body(), "focus.txt") == 0);
  route("GET", "/api/darklevels", token, "", false);
  CHECK(code() == 200 && strcmp(body(), "darklevels") == 0);
  route("GET", "/api/darklevels", "", "", false);
  CHECK(code() == 401);
  route("PUT", "/api/darklevels", token, "DKH1", false);
  CHECK(code() == 409 && strstr(body(), "a scan runs") != NULL);
  CHECK(strcmp(g_stored_name, "faulty.txt") == 0);
  route("POST", "/api/focus.txt", token, "", false);
  CHECK(code() == 404);

  route("GET", "/api/focusmap", token, "", false);
  CHECK(code() == 200 && strncmp(body(), "# focusmap 3\n", 13) == 0);
  route("GET", "/api/focusmap/status", token, "", false);
  CHECK(strcmp(body(),
               "{\"state\":\"missing\",\"records\":0,\"dirty\":false,"
               "\"store_failed\":false}") == 0);
  route("PUT", "/api/focusmap", token, "nonsense\n", false);
  CHECK(code() == 400);
  route("PUT", "/api/focusmap", token, "24x217 4000 offset -350 3 20261114\n",
        false);
  CHECK(code() == 200);
  route("DELETE", "/api/focusmap", token, "", false);
  CHECK(code() == 200 && strcmp(body(), "{\"ok\":true}") == 0);
  route("GET", "/api/focusmap/status", token, "", false);
  CHECK(strstr(body(), "\"records\":0,\"dirty\":false") != NULL);
  route("GET", "/api/ledger", "", "", false);
  CHECK(code() == 200 && strcmp(body(), "[]") == 0);

  route("DELETE", "/api/session", token, "", false);
  CHECK(code() == 409 && strstr(body(), "busy") != NULL);

  g_now_ms += 500;
  sc_api_run_watchdog(&g_api);
  CHECK(g_log[0] == 0 && g_gone == 0);
  g_now_ms += 1000;
  sc_api_run_watchdog(&g_api);
  CHECK(strcmp(g_log, "the controller is gone: the job ends") == 0);
  CHECK(g_gone == 1);
  CHECK(sc_api_touch(&g_api, "") == SC_API_NO_TOKEN);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

static void test_a_request_with_the_controllers_token_keeps_it_alive(void) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_data_init(&g_api_data);
  sc_api_config api = make_config(1000);
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);
  route("POST", "/api/session", "", "", false);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  route("POST", "/api/tasks", token, TASK_JSON, false);
  CHECK(code() == 202);
  g_log[0] = 0;
  g_now_ms += 900;
  route("GET", "/api/status", token, "", false);
  g_now_ms += 900;
  sc_api_run_watchdog(&g_api);
  CHECK(g_log[0] == 0);
  CHECK(sc_api_touch(&g_api, token) == SC_API_CONTROLLER);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

#define FIRST_TOKEN "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf"

static void pass_ms_with_the_watchdog(uint32_t ms) {
  for(uint32_t passed_ms = 0; passed_ms < ms; passed_ms += 1000) {
    g_now_ms += 1000;
    sc_api_run_watchdog(&g_api);
  }
}

static void check_claim_is(int wanted_code, const char* wanted_text) {
  route("POST", "/api/session", "", "", false);
  CHECK(code() == wanted_code && strstr(body(), wanted_text) != NULL);
}

static void test_control_is_kept_30_s_after_the_last_work(void) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_data_init(&g_api_data);
  sc_api_config api = make_config(SC_SESSION_ALIVE_MS);
  g_now_ms = UINT32_MAX - 100000;
  sc_api_init(&g_api, &api);
  route("POST", "/api/session", "", "", false);
  CHECK(sc_api_stream_opened(&g_api, FIRST_TOKEN));

  route("POST", "/api/tasks", FIRST_TOKEN, TASK_JSON, false);
  CHECK(code() == 202);
  pass_ms_with_the_watchdog(60000);
  check_claim_is(409, "busy");
  route("DELETE", "/api/tasks/1", FIRST_TOKEN, "", false);
  pass_ms_with_the_watchdog(30000);
  check_claim_is(409, "held");

  CHECK(sc_data_begin(&g_api_data, 1, NULL) == 0);
  CHECK(sc_data_push(&g_api_data, 1, SC_DATA_END, (const uint8_t*)"x", 1,
                     NULL) == 0);
  sc_data_close(&g_api_data, 1);
  pass_ms_with_the_watchdog(60000);
  check_claim_is(409, "held");
  CHECK(sc_data_ack(&g_api_data, 1, 1));

  route("PUT", "/api/session?unfinished=1", "", "", false);
  CHECK(code() == 401);
  route("PUT", "/api/session?unfinished=1", "beef", "", false);
  CHECK(code() == 403);
  route("PUT", "/api/session?unfinished=yes", FIRST_TOKEN, "", false);
  CHECK(code() == 422);
  route("PUT", "/api/session?unfinished=1", FIRST_TOKEN, "", false);
  CHECK(code() == 200);
  pass_ms_with_the_watchdog(60000);
  check_claim_is(409, "held");
  route("PUT", "/api/session?unfinished=0", FIRST_TOKEN, "", false);
  CHECK(code() == 200);
  pass_ms_with_the_watchdog(30000);
  route("GET", "/api/tasks", FIRST_TOKEN, "", false);
  check_claim_is(409, "held");
  pass_ms_with_the_watchdog(1000);
  route("GET", "/api/tasks", FIRST_TOKEN, "", false);
  check_claim_is(200, "\"token\"");
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

static char g_focusmap_stored[1024];
static bool g_focusmap_store_fails;

static int32_t keep_the_focusmap(void* context, const char* text,
                                 size_t length) {
  (void)context;
  if(g_focusmap_store_fails) return -1;
  snprintf(g_focusmap_stored, sizeof g_focusmap_stored, "%.*s", (int)length,
           text);
  return 0;
}

static char g_focusmap_text[1024];

static void* lend_the_focusmap_text(void* context, size_t bytes) {
  (void)context;
  return bytes <= sizeof g_focusmap_text ? g_focusmap_text : NULL;
}

static void take_back_the_focusmap_text(void* context, void* bytes) {
  (void)context;
  (void)bytes;
}

static int32_t store_the_test_focus_map_now(void) {
  const sc_focusmap_buffer buffer = {lend_the_focusmap_text,
                                     take_back_the_focusmap_text, NULL};
  return sc_focusmap_flush(&g_api_focusmap, &buffer);
}

static void test_a_focusmap_put_with_store_stores_it_at_once(void) {
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_the_focusmap, NULL);
  sc_events_init(&g_api_events, 7);
  sc_data_init(&g_api_data);
  sc_api_config api = make_config(1000);
  api.store_the_focus_map_now = store_the_test_focus_map_now;
  sc_api_init(&g_api, &api);
  route("POST", "/api/session", "", "", false);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  g_focusmap_stored[0] = 0;

  route("PUT", "/api/focusmap", token, "24x217 4000 offset -350 3 20261114\n",
        false);
  CHECK(code() == 200 && g_focusmap_stored[0] == 0);
  route("PUT", "/api/focusmap?store=1", token,
        "24x217 3000 offset -300 1 20261114\n", false);
  CHECK(code() == 200 &&
        strcmp(body(), "{\"ok\":true,\"changed\":1}") == 0 &&
        strstr(g_focusmap_stored, "24x217 4000 offset -350 3") != NULL &&
        strstr(g_focusmap_stored, "24x217 3000 offset -300 1") != NULL);
  route("GET", "/api/focusmap/status", token, "", false);
  CHECK(strstr(body(), "\"dirty\":false,\"store_failed\":false") != NULL);

  g_focusmap_store_fails = true;
  route("PUT", "/api/focusmap?store=1", token,
        "24x217 2000 offset -200 1 20261114\n", false);
  CHECK(code() == 500 &&
        strstr(body(), "merged but not stored (the store failed)") != NULL);
  route("GET", "/api/focusmap/status", token, "", false);
  CHECK(strstr(body(), "\"dirty\":true,\"store_failed\":true") != NULL);
  g_focusmap_store_fails = false;
  route("PUT", "/api/focusmap?store=1", token, "nonsense\n", false);
  CHECK(code() == 400);
  CHECK(strstr(g_focusmap_stored, "24x217 2000") == NULL);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

static bool open_events(sc_api_reply* reply, const char* token,
                        uint32_t waited_ms) {
  sc_api_request request = {
    "GET", "/api/tasks/events", "", token, "", "", false, "", 0};
  memset(reply, 0, sizeof *reply);
  return sc_api_open_events(&g_api, &request, waited_ms, reply);
}

static void test_event_stream(void) {
  static sc_api_reply viewer, other, third, controller, newer;
  static char out[8192];
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_api_config api = make_config(900);
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);
  sc_events_queue(&g_api_events);

  CHECK(open_events(&viewer, "", 0));
  int32_t n = sc_api_reply_pull(&viewer, out, sizeof out);
  out[n] = 0;
  CHECK(strstr(out, "Content-Type: text/event-stream\r\n") != NULL &&
        strcmp(out + n - 4, "\r\n\r\n") == 0);
  n = sc_api_reply_pull(&viewer, out, sizeof out);
  out[n] = 0;
  const char* session_head = "id: 1\nevent: session\ndata: {\"rev\":1,";
  CHECK(strncmp(out, session_head, strlen(session_head)) == 0);
  CHECK(strstr(out,
               "id: 2\nevent: queue\ndata: {\"rev\":2,\"boot\":7,"
               "\"is_park_failed\":false,\"tasks\":[]}\n\n") != NULL);
  CHECK(strcmp(out + n - 2, "\n\n") == 0);
  CHECK(sc_api_reply_pull(&viewer, out, sizeof out) == SC_API_PULL_NOTHING);
  sc_events_line(&g_api_events, 4, "hi");
  n = sc_api_reply_pull(&viewer, out, sizeof out);
  out[n] = 0;
  CHECK(
    strcmp(out, "id: 3\nevent: line\ndata: {\"id\":4,\"text\":\"hi\"}\n\n") ==
    0);
  g_now_ms += 299;
  CHECK(sc_api_reply_pull(&viewer, out, sizeof out) == SC_API_PULL_NOTHING);
  g_now_ms += 1;
  n = sc_api_reply_pull(&viewer, out, sizeof out);
  CHECK(n == 13 && memcmp(out, ": keepalive\n\n", 13) == 0);

  CHECK(open_events(&other, "", 0));
  CHECK(open_events(&third, "", 0) == false);
  CHECK(open_events(&third, "", SC_CAPS_TAKE_WAIT_MS - 1) == false);
  CHECK(open_events(&third, "", SC_CAPS_TAKE_WAIT_MS));
  CHECK(third.head.code == 503 && third.head.is_keep_alive == false);
  sc_api_reply_end(&other);
  CHECK(open_events(&third, "", 0) && third.body == SC_API_BODY_STREAM);
  sc_api_reply_end(&third);

  route("POST", "/api/session", "", "", false);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  CHECK(open_events(&controller, token, 0));
  CHECK(g_api.session.open_streams == 1);
  CHECK(open_events(&newer, token, 0) == false);
  CHECK(sc_api_reply_pull(&controller, out, sizeof out) > 0);
  CHECK(sc_api_reply_pull(&controller, out, sizeof out) == SC_API_PULL_FAILED);
  CHECK(g_api.session.open_streams == 0);
  CHECK(open_events(&newer, token, 50) && newer.body == SC_API_BODY_STREAM);
  CHECK(g_api.session.open_streams == 1);
  sc_events_stop(&g_api_events);
  CHECK(sc_api_reply_pull(&newer, out, sizeof out) > 0);
  CHECK(sc_api_reply_pull(&newer, out, sizeof out) == SC_API_PULL_FAILED);
  CHECK(sc_api_reply_pull(&viewer, out, sizeof out) == SC_API_PULL_FAILED);
  CHECK(g_api.session.open_streams == 0);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

static size_t client_frame(uint8_t opcode, const char* payload, size_t n,
                           uint8_t* out) {
  static const uint8_t mask[4] = {0x11, 0x22, 0x33, 0x44};
  out[0] = (uint8_t)(0x80 | opcode);
  out[1] = (uint8_t)(0x80 | n);
  memcpy(out + 2, mask, 4);
  for(size_t i = 0; i < n; i++)
    out[6 + i] = (uint8_t)(payload[i] ^ mask[i % 4]);
  return 6 + n;
}

static void say_text(sc_api_socket* socket, const char* text) {
  uint8_t frame[160];
  size_t n = client_frame(0x1, text, strlen(text), frame);
  sc_api_socket_received(socket, frame, n);
}

static int close_code_of(const uint8_t* out, int32_t n) {
  if(n < 4 || out[0] != 0x88) return -1;
  return out[2] << 8 | out[3];
}

static void test_data_socket(void) {
  static uint8_t out[4096];
  static uint8_t record[40000];
  sc_queue_config config;
  memset(&config, 0, sizeof config);
  config.lens = &ft_lens_default;
  config.lamp = 255;
  config.ledger = &g_api_ledger;
  sc_ledger_init(&g_api_ledger, 7);
  sc_queue_init(&g_api_queue, &config);
  sc_focusmap_init(&g_api_focusmap, keep_nothing, NULL);
  sc_events_init(&g_api_events, 7);
  sc_data_init(&g_api_data);
  sc_api_config api = make_config(30000);
  api.data_socket_ping_ms = 4000;
  g_now_ms = 5000;
  sc_api_init(&g_api, &api);

  sc_api_socket* a = sc_api_socket_open(&g_api);
  CHECK(a != NULL);
  CHECK(sc_api_socket_pull(a, out, sizeof out) == 0);
  say_text(a, "hello");
  int32_t n = sc_api_socket_pull(a, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_NO_TOKEN);
  CHECK(sc_api_socket_pull(a, out, sizeof out) == 0);
  uint8_t frame[160];
  size_t length = client_frame(0x8, "\x03\xe8", 2, frame);
  sc_api_socket_received(a, frame, length);
  CHECK(sc_api_socket_pull(a, out, sizeof out) == -1);
  sc_api_socket_end(a);

  route("POST", "/api/session", "", "", false);
  const char* token = "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf";
  route("POST", "/api/tasks", token, TASK_JSON, false);
  CHECK(code() == 202);
  for(size_t i = 0; i < sizeof record; i++) record[i] = (uint8_t)i;
  CHECK(sc_data_begin(&g_api_data, 1, NULL) == 0);
  CHECK(sc_data_push(&g_api_data, 1, SC_DATA_HEADER, record, sizeof record,
                     NULL) == 0);

  sc_api_socket* b = sc_api_socket_open(&g_api);
  char hello[64];
  snprintf(hello, sizeof hello, "hello %s", token);
  say_text(b, hello);
  CHECK(b->has_hello);
  say_text(b, "open 1 0");
  size_t total = 0;
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(n == (int32_t)sizeof out && out[0] == 0x82 && out[1] == 126);
  size_t wire = (size_t)(out[2] << 8 | out[3]);
  CHECK(wire > sizeof record);
  total = (size_t)n - 4;
  length = client_frame(0x9, "p", 1, frame);
  sc_api_socket_received(b, frame, length);
  while(total < wire) {
    n = sc_api_socket_pull(b, out, sizeof out);
    CHECK(n > 0 && out[0] != 0x8a);
    total += (size_t)n;
  }
  CHECK(total == wire);
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(n == 3 && out[0] == 0x8a && out[1] == 1 && out[2] == 'p');
  CHECK(sc_api_socket_pull(b, out, sizeof out) == 0);
  say_text(b, "ack 1 1");
  CHECK(sc_api_socket_pull(b, out, sizeof out) == 0);
  g_now_ms += api.data_socket_ping_ms;
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(n == 2 && out[0] == 0x89 && out[1] == 0);
  say_text(b, "open x");

  sc_api_socket* c = sc_api_socket_open(&g_api);
  CHECK(c != NULL);
  sc_api_socket* d = sc_api_socket_open(&g_api);
  CHECK(d != NULL);
  sc_api_socket* e = sc_api_socket_open(&g_api);
  CHECK(e == NULL);
  n = sc_api_socket_pull(b, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_BAD);
  say_text(c, hello);
  CHECK(c->has_hello);
  g_now_ms += SC_API_SOCKET_CLOSE_HANDSHAKE_WAIT_MS;
  CHECK(sc_api_socket_pull(b, out, sizeof out) == -1);
  sc_api_socket_end(b);
  sc_api_socket* f = sc_api_socket_open(&g_api);
  CHECK(f != NULL);
  say_text(f, hello);
  n = sc_api_socket_pull(c, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_REPLACED);
  CHECK(f->has_hello);

  g_now_ms += SC_API_SOCKET_HELLO_MS;
  sc_api_socket_received(f, frame, 0);
  n = sc_api_socket_pull(d, out, sizeof out);
  CHECK(close_code_of(out, n) == SC_API_CLOSE_NO_TOKEN);
  g_now_ms += 2 * api.data_socket_ping_ms;
  CHECK(sc_api_socket_pull(f, out, sizeof out) == -1);
  sc_api_socket_end(c);
  sc_api_socket_end(d);
  sc_api_socket_end(f);
  CHECK(g_api.caps.slots_held[SC_CAPS_DATA_SOCKET] == 0 &&
        g_api.caps.slots_held[SC_CAPS_DATA_PENDING] == 0);
  sc_data_destroy(&g_api_data);
  sc_queue_destroy(&g_api_queue);
  sc_ledger_destroy(&g_api_ledger);
  sc_focusmap_destroy(&g_api_focusmap);
}

static bool is_private_use_close_code(int code) {
  return code >= SC_API_CLOSE_PRIVATE_USE_FIRST &&
         code <= SC_API_CLOSE_PRIVATE_USE_LAST;
}

static void test_close_codes_are_rfc_6455_7_4_2_private_use_4000_to_4999(void) {
  CHECK(SC_API_CLOSE_PRIVATE_USE_FIRST == 4000);
  CHECK(SC_API_CLOSE_PRIVATE_USE_LAST == 4999);
  CHECK(is_private_use_close_code(SC_API_CLOSE_REPLACED));
  CHECK(is_private_use_close_code(SC_API_CLOSE_BAD));
  CHECK(is_private_use_close_code(SC_API_CLOSE_NO_TOKEN));
  CHECK(is_private_use_close_code(SC_API_CLOSE_NOT_CONTROLLER));
  CHECK(is_private_use_close_code(SC_API_CLOSE_NO_TASK));
  CHECK(is_private_use_close_code(SC_API_CLOSE_RECORDS_GONE));
  CHECK(is_private_use_close_code(SC_API_CLOSE_BUSY));
}

int main(void) {
  test_close_codes_are_rfc_6455_7_4_2_private_use_4000_to_4999();
  test_a_fixed_reply_goes_whole_with_its_head_in_one_pull();
  test_an_error_is_escaped_and_a_closing_request_closes();
  test_a_fixed_body_too_long_is_a_500();
  test_json_too_long_is_a_500();
  test_a_long_error_is_cut_and_stays_json();
  test_a_redirect_too_long_is_a_400();
  test_an_etag_longer_than_the_reply_room_is_cut();
  test_a_state_over_state_max_gets_no_room();
  test_a_redirect_has_a_location_and_no_body();
  test_not_modified_has_no_length_and_keeps_the_connection();
  test_pieces_several_to_a_pull_while_a_whole_one_fits();
  test_a_failing_piece_fails_the_pull_and_ends_the_state();
  test_a_body_short_of_or_past_its_length_fails();
  test_a_replaced_or_dropped_reply_ends_its_state_once();
  test_chunked_framing();
  test_an_empty_chunked_body_is_only_the_last_chunk();
  test_owned_memory_released_once_sent();
  test_owned_memory_replaced_unsent_is_released_all_the_same();
  test_borrowed_memory_is_sent_and_never_released();
  test_a_borrowed_body_goes_out_through_a_small_buffer();
  test_a_stream_sends_its_head_alone_and_closes();
  test_snapshot_rendered_live_from_the_queue();
  test_routes();
  test_a_request_with_the_controllers_token_keeps_it_alive();
  test_control_is_kept_30_s_after_the_last_work();
  test_a_focusmap_put_with_store_stores_it_at_once();
  test_a_focusmap_put_with_store_stores_it_at_once();
  test_event_stream();
  test_data_socket();
  return TEST_DONE();
}
