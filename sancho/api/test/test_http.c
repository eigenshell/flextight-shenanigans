/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_http.h"
#include "test/ftest.h"

static sc_http_parser g_parser;
static sc_http_request g_request;

static const char BROWSER[] =
  "GET /api/tasks/events?since=5&token=ab%2Bc HTTP/1.1\r\n"
  "host: scanner.local:8443\r\n"
  "User-Agent: Mozilla/5.0 (X11; Linux x86_64)\r\n"
  "LAST-EVENT-ID:   41  \r\n"
  "If-None-Match: \"1a-2b\"\r\n"
  "Host: second.local\r\n"
  "Accept: text/event-stream\r\n"
  "\r\n";

static sc_http_feed_result feed(const char* text, size_t* used) {
  sc_http_reset(&g_parser);
  return sc_http_feed(&g_parser, text, strlen(text), used, &g_request);
}

static void test_first_host_trimmed_any_case_and_the_query_token(void) {
  size_t used = 0;
  CHECK(feed(BROWSER, &used) == SC_HTTP_HEAD);
  CHECK(used == strlen(BROWSER));
  CHECK(strcmp(g_request.method, "GET") == 0);
  CHECK(strcmp(g_request.raw_target,
               "/api/tasks/events?since=5&token=ab%2Bc") == 0);
  CHECK(strcmp(g_request.decoded_path, "/api/tasks/events") == 0);
  CHECK(strcmp(g_request.raw_query, "since=5&token=ab%2Bc") == 0);
  CHECK(strcmp(g_request.host, "scanner.local:8443") == 0);
  CHECK(strcmp(g_request.last_event_id, "41") == 0);
  CHECK(strcmp(g_request.if_none_match, "\"1a-2b\"") == 0);
  CHECK(strcmp(g_request.token, "ab+c") == 0);
  CHECK(g_request.content_length == 0 && g_request.is_keep_alive);
  CHECK(!g_request.is_websocket && g_request.websocket_key[0] == 0);
}

static void test_a_head_fed_byte_by_byte_is_whole_at_its_last_byte(void) {
  size_t used = 0;
  sc_http_reset(&g_parser);
  size_t n = strlen(BROWSER);
  for(size_t at = 0; at < n; at++) {
    sc_http_feed_result result =
      sc_http_feed(&g_parser, BROWSER + at, 1, &used, &g_request);
    CHECK(used == 1);
    CHECK(result == (at + 1 < n ? SC_HTTP_MORE : SC_HTTP_HEAD));
  }
  CHECK(strcmp(g_request.decoded_path, "/api/tasks/events") == 0);
  CHECK(strcmp(g_request.last_event_id, "41") == 0);
}

static void test_a_body_after_its_head_and_two_requests_on_one_read(void) {
  static const char TWO[] =
    "PUT /api/focus.txt HTTP/1.1\r\nX-Scanner-Token: t1\r\n"
    "Content-Length: 5\r\n\r\nhello"
    "GET /api/status?token=t2 HTTP/1.1\r\nConnection: close\r\n\r\n";
  size_t used = 0, at = 0, n = strlen(TWO);
  sc_http_reset(&g_parser);
  CHECK(sc_http_feed(&g_parser, TWO, n, &used, &g_request) == SC_HTTP_HEAD);
  CHECK(strcmp(g_request.method, "PUT") == 0);
  CHECK(g_request.content_length == 5 && strcmp(g_request.token, "t1") == 0);
  at = used;
  CHECK(memcmp(TWO + at, "hello", 5) == 0);
  at += 5;
  sc_http_reset(&g_parser);
  CHECK(sc_http_feed(&g_parser, TWO + at, n - at, &used, &g_request) ==
        SC_HTTP_HEAD);
  CHECK(at + used == n);
  CHECK(strcmp(g_request.decoded_path, "/api/status") == 0);
  CHECK(strcmp(g_request.token, "t2") == 0);
  CHECK(!g_request.is_keep_alive);
}

static void test_an_event_source_sends_no_headers_so_the_query_holds_its_token(
  void) {
  size_t used;
  CHECK(feed("GET /api/tasks/events?token=es HTTP/1.1\r\n"
             "Accept: text/event-stream\r\n\r\n",
             &used) == SC_HTTP_HEAD);
  CHECK(strcmp(g_request.token, "es") == 0);
}

static void test_the_header_token_wins_over_the_query_token(void) {
  size_t used;
  CHECK(feed("GET /a?token=q HTTP/1.1\r\nX-Scanner-Token: h\r\n\r\n", &used) ==
        SC_HTTP_HEAD);
  CHECK(strcmp(g_request.token, "h") == 0);
}

static void test_http_1_0_or_no_version_closes(void) {
  size_t used;
  CHECK(feed("GET / HTTP/1.0\r\n\r\n", &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_keep_alive);
  CHECK(feed("GET /\r\n\r\n", &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_keep_alive && strcmp(g_request.decoded_path, "/") == 0);
}

static void test_websocket(void) {
  size_t used;
  CHECK(feed("GET /api/data HTTP/1.1\r\nUpgrade: WebSocket\r\n"
             "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Version: 13\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n",
             &used) == SC_HTTP_HEAD);
  CHECK(g_request.is_websocket);
  CHECK(strcmp(g_request.websocket_key, "dGhlIHNhbXBsZSBub25jZQ==") == 0);
}

static void test_no_upgrade_without_version_13_and_a_short_key(void) {
  size_t used;
  CHECK(feed("GET /api/data HTTP/1.1\r\nUpgrade: websocket\r\n"
             "Connection: Upgrade\r\nSec-WebSocket-Version: 12\r\n"
             "Sec-WebSocket-Key: k\r\n\r\n",
             &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_websocket);
  CHECK(feed("GET /api/data HTTP/1.1\r\nUpgrade: websocket\r\n"
             "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n\r\n",
             &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_websocket);
  CHECK(feed("GET /api/data HTTP/1.1\r\nUpgrade: websocket\r\n"
             "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
             "Sec-WebSocket-Key: 0123456789012345678901234567890123\r\n\r\n",
             &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_websocket && g_request.websocket_key[0] == 0);
}

static void test_refusals(void) {
  size_t used;
  const char* bad[] = {
    "\r\n\r\n",
    "GET\r\n\r\n",
    " / HTTP/1.1\r\n\r\n",
    "TOOLONGVERB / HTTP/1.1\r\n\r\n",
    "GET /a%zz HTTP/1.1\r\n\r\n",
    "GET /a%0 HTTP/1.1\r\n\r\n",
    "GET /a%00b HTTP/1.1\r\n\r\n",
    "PUT / HTTP/1.1\r\nContent-Length: 1x\r\n\r\n",
    "PUT / HTTP/1.1\r\nContent-Length: -1\r\n\r\n",
    "PUT / HTTP/1.1\r\nContent-Length: \r\n\r\n",
    "PUT / HTTP/1.1\r\nContent-Length: 2147483648\r\n\r\n",
    "GET /a\rSet-Cookie:x=y HTTP/1.1\r\nHost: 192.0.2.5\r\n\r\n",
    "GET /a\nSet-Cookie:x=y HTTP/1.1\r\nHost: 192.0.2.5\r\n\r\n",
    "GET /a\x7f HTTP/1.1\r\n\r\n",
    "GET /a\tb HTTP/1.1\r\n\r\n",
    "GET /a HTTP/1.1\r\nHost: 192.0.2.5\rX: y\r\n\r\n",
    "GET /a HTTP/1.1\r\nX-Note: a\nb\r\n\r\n",
    "GET /a HTTP/1.1\r\nX-Note: a\x01b\r\n\r\n",
  };
  for(size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    CHECK(feed(bad[i], &used) == SC_HTTP_BAD);
  }
  CHECK(feed("GET /a HTTP/1.1\r\nUser-Agent: a\tb \x80\r\n\r\n", &used) ==
        SC_HTTP_HEAD);
  CHECK(feed("PUT / HTTP/1.1\r\nContent-Length: 2147483647\r\n\r\n", &used) ==
        SC_HTTP_HEAD);
  CHECK(g_request.content_length == 2147483647u);
  sc_http_refusal refusal = sc_http_refusal_of(SC_HTTP_BAD);
  CHECK(refusal.code == 400);
  CHECK(strcmp(refusal.message, "bad request") == 0);
}

static void check_refused_as_chunked(const char* head) {
  size_t used = 0;
  CHECK(feed(head, &used) == SC_HTTP_CHUNKED_BODY);
  CHECK(used == strlen(head));
  sc_http_refusal refusal = sc_http_refusal_of(SC_HTTP_CHUNKED_BODY);
  CHECK(refusal.code == 400);
  CHECK(strcmp(refusal.message, "chunked bodies are not supported") == 0);
}

static void test_transfer_encoding_is_refused(void) {
  check_refused_as_chunked(
    "POST /setup/join HTTP/1.1\r\nHost: 192.168.4.1\r\n"
    "Transfer-Encoding: chunked\r\n\r\n");
  check_refused_as_chunked(
    "PUT /a HTTP/1.1\r\ntransfer-encoding: gzip, "
    "chunked\r\nContent-Length: 5\r\n\r\n");
  check_refused_as_chunked(
    "GET / HTTP/1.1\r\nTRANSFER-ENCODING:identity\r\n"
    "\r\n");
  size_t used = 0;
  CHECK(feed("POST /a HTTP/1.1\r\nX-Transfer-Encoding: chunked\r\n"
             "Content-Length: 0\r\n\r\n",
             &used) == SC_HTTP_HEAD);
}

static void test_a_path_over_path_max_is_a_400(void) {
  size_t used;
  static char head[SC_HTTP_HEAD_MAX + 64];
  memset(head, 0, sizeof head);
  memcpy(head, "GET /", 5);
  memset(head + 5, 'p', SC_HTTP_PATH_MAX);
  strcat(head, " HTTP/1.1\r\n\r\n");
  CHECK(feed(head, &used) == SC_HTTP_BAD);
}

static void test_a_head_over_head_max_is_a_431_whole_or_in_pieces(void) {
  size_t used;
  static char head[SC_HTTP_HEAD_MAX + 64];
  memset(head, 0, sizeof head);
  memcpy(head, "GET / HTTP/1.1\r\nX: ", 19);
  memset(head + 19, 'x', SC_HTTP_HEAD_MAX);
  CHECK(feed(head, &used) == SC_HTTP_TOO_LARGE);
  sc_http_reset(&g_parser);
  sc_http_feed_result result = SC_HTTP_MORE;
  for(size_t at = 0; result == SC_HTTP_MORE; at += 100) {
    result = sc_http_feed(&g_parser, head + at, 100, &used, &g_request);
  }
  CHECK(result == SC_HTTP_TOO_LARGE);
  CHECK(sc_http_refusal_of(SC_HTTP_TOO_LARGE).code == 431);
}

static void test_a_head_of_exactly_head_max_is_read(void) {
  size_t used;
  static char head[SC_HTTP_HEAD_MAX + 64];
  memset(head, 0, sizeof head);
  memcpy(head, "GET / HTTP/1.1\r\nX: ", 19);
  memset(head + 19, 'x', SC_HTTP_HEAD_MAX - 19 - 4);
  strcat(head, "\r\n\r\n");
  CHECK(strlen(head) == SC_HTTP_HEAD_MAX);
  CHECK(feed(head, &used) == SC_HTTP_HEAD && used == SC_HTTP_HEAD_MAX);
}

static void test_param(void) {
  char out[16];
  CHECK(sc_http_param("a=1&token=x%20y+z&b=2", "token", out, sizeof out) == 0);
  CHECK(strcmp(out, "x y z") == 0);
  CHECK(sc_http_param("tokens=1", "token", out, sizeof out) == -1);
  CHECK(sc_http_param("", "token", out, sizeof out) == -1);
  CHECK(sc_http_param("token=0123456789abcdef", "token", out, sizeof out) ==
        -1);
}

static void test_reply_head(void) {
  char out[320];
  sc_http_head json = {
    200, "application/json", 12, "no-store", NULL, NULL, NULL, true, false};
  const char* want =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Content-Length: 12\r\nCache-Control: no-store\r\n"
    "Connection: keep-alive\r\n\r\n";
  CHECK(sc_http_format_head(&json, out, sizeof out) == (int32_t)strlen(want));
  CHECK(strcmp(out, want) == 0);
}

static void test_an_event_stream_head_has_no_length_and_closes(void) {
  char out[320];
  sc_http_head stream = {200,
                         "text/event-stream",
                         SC_HTTP_NO_LENGTH,
                         "no-store",
                         NULL,
                         NULL,
                         NULL,
                         false,
                         false};
  CHECK(sc_http_format_head(&stream, out, sizeof out) > 0);
  CHECK(strcmp(out,
               "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
               "Cache-Control: no-store\r\nConnection: close\r\n\r\n") == 0);
}

static void test_not_modified_redirect_and_gzip_heads(void) {
  char out[320];
  sc_http_head same = {304,        NULL,      SC_HTTP_NO_LENGTH,
                       "no-cache", "\"1-2\"", NULL,
                       NULL,       true,      false};
  CHECK(sc_http_format_head(&same, out, sizeof out) > 0);
  CHECK(strstr(out, "HTTP/1.1 304 Not Modified\r\n") == out);
  CHECK(strstr(out, "ETag: \"1-2\"\r\n") != NULL);
  CHECK(strstr(out, "Content-Length") == NULL);
  sc_http_head moved = {301,    NULL,  0,    NULL, NULL, "https://s/x?y",
                        "gzip", false, false};
  CHECK(sc_http_format_head(&moved, out, sizeof out) > 0);
  CHECK(strstr(out, "Location: https://s/x?y\r\n") != NULL);
  CHECK(strstr(out, "Content-Length: 0\r\n") != NULL);
  CHECK(strstr(out, "Content-Encoding: gzip\r\n") != NULL);
}

static void test_a_chunked_head_has_no_length_and_keeps_the_connection(void) {
  char out[320];
  sc_http_head chunked = {200,
                          "application/json",
                          SC_HTTP_NO_LENGTH,
                          "no-store",
                          NULL,
                          NULL,
                          NULL,
                          true,
                          true};
  CHECK(sc_http_format_head(&chunked, out, sizeof out) > 0);
  CHECK(strcmp(out,
               "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
               "Cache-Control: no-store\r\nTransfer-Encoding: chunked\r\n"
               "Connection: keep-alive\r\n\r\n") == 0);
}

static void test_a_head_that_does_not_fit_is_minus_1_and_empty(void) {
  char out[320];
  sc_http_head json = {
    200, "application/json", 12, "no-store", NULL, NULL, NULL, true, false};
  CHECK(sc_http_format_head(&json, out, 40) == -1 && out[0] == 0);
  CHECK(strcmp(sc_http_reason(431), "Request Header Fields Too Large") == 0);
  CHECK(strcmp(sc_http_reason(299), "Error") == 0);
}

int main(void) {
  test_first_host_trimmed_any_case_and_the_query_token();
  test_a_head_fed_byte_by_byte_is_whole_at_its_last_byte();
  test_a_body_after_its_head_and_two_requests_on_one_read();
  test_an_event_source_sends_no_headers_so_the_query_holds_its_token();
  test_the_header_token_wins_over_the_query_token();
  test_http_1_0_or_no_version_closes();
  test_websocket();
  test_no_upgrade_without_version_13_and_a_short_key();
  test_refusals();
  test_transfer_encoding_is_refused();
  test_a_path_over_path_max_is_a_400();
  test_a_head_over_head_max_is_a_431_whole_or_in_pieces();
  test_a_head_of_exactly_head_max_is_read();
  test_param();
  test_reply_head();
  test_an_event_stream_head_has_no_length_and_closes();
  test_not_modified_redirect_and_gzip_heads();
  test_a_chunked_head_has_no_length_and_keeps_the_connection();
  test_a_head_that_does_not_fit_is_minus_1_and_empty();
  return TEST_DONE();
}
