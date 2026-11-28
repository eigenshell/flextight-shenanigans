/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_http: a request head whole, byte by byte, with its body after it,
 * two on one connection; the headers ftwebd reads (names in any case,
 * the first of a repeat, blanks trimmed), the token's two ways, the
 * WebSocket upgrade, keep-alive and close; every refusal (a bad line, a
 * bad length or escape, a head too long); the query's values; a reply's
 * head (pinned bytes). */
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
  "host: sancho.local:8443\r\n"
  "User-Agent: Mozilla/5.0 (X11; Linux x86_64)\r\n"
  "LAST-EVENT-ID:   41  \r\n"
  "If-None-Match: \"1a-2b\"\r\n"
  "Host: second.local\r\n"
  "Accept: text/event-stream\r\n"
  "\r\n";

/* text fed whole: the result, the bytes the head took */
static sc_http_feed_result feed(const char* text, size_t* used) {
  sc_http_reset(&g_parser);
  return sc_http_feed(&g_parser, text, strlen(text), used, &g_request);
}

static void test_browser_head(void) {
  size_t used = 0;
  CHECK(feed(BROWSER, &used) == SC_HTTP_HEAD);
  CHECK(used == strlen(BROWSER));
  CHECK(strcmp(g_request.method, "GET") == 0);
  CHECK(strcmp(g_request.target, "/api/tasks/events?since=5&token=ab%2Bc") ==
        0);
  CHECK(strcmp(g_request.path, "/api/tasks/events") == 0);
  CHECK(strcmp(g_request.query, "since=5&token=ab%2Bc") == 0);
  /* the first Host; blanks trimmed; names in any case */
  CHECK(strcmp(g_request.host, "sancho.local:8443") == 0);
  CHECK(strcmp(g_request.last_event_id, "41") == 0);
  CHECK(strcmp(g_request.if_none_match, "\"1a-2b\"") == 0);
  /* no X-Sancho-Token: the query's, decoded */
  CHECK(strcmp(g_request.token, "ab+c") == 0);
  CHECK(g_request.content_length == 0 && g_request.is_keep_alive);
  CHECK(!g_request.is_websocket && g_request.websocket_key[0] == 0);

  /* byte by byte: the same, the head whole at its last byte */
  sc_http_reset(&g_parser);
  size_t n = strlen(BROWSER);
  for(size_t at = 0; at < n; at++) {
    sc_http_feed_result result =
      sc_http_feed(&g_parser, BROWSER + at, 1, &used, &g_request);
    CHECK(used == 1);
    CHECK(result == (at + 1 < n ? SC_HTTP_MORE : SC_HTTP_HEAD));
  }
  CHECK(strcmp(g_request.path, "/api/tasks/events") == 0);
  CHECK(strcmp(g_request.last_event_id, "41") == 0);
}

/* the head and its body in one read; two requests on one connection */
static void test_body_and_keep_alive(void) {
  static const char TWO[] =
    "PUT /api/focus.txt HTTP/1.1\r\nX-Sancho-Token: t1\r\n"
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
  CHECK(strcmp(g_request.path, "/api/status") == 0);
  CHECK(strcmp(g_request.token, "t2") == 0);
  CHECK(!g_request.is_keep_alive);
  /* the header's token wins over the query's */
  CHECK(feed("GET /a?token=q HTTP/1.1\r\nX-Sancho-Token: h\r\n\r\n", &used) ==
        SC_HTTP_HEAD);
  CHECK(strcmp(g_request.token, "h") == 0);
  /* HTTP/1.0, or no version: the connection closes */
  CHECK(feed("GET / HTTP/1.0\r\n\r\n", &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_keep_alive);
  CHECK(feed("GET /\r\n\r\n", &used) == SC_HTTP_HEAD);
  CHECK(!g_request.is_keep_alive && strcmp(g_request.path, "/") == 0);
}

static void test_websocket(void) {
  size_t used;
  CHECK(feed("GET /api/data HTTP/1.1\r\nUpgrade: WebSocket\r\n"
             "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Version: 13\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n",
             &used) == SC_HTTP_HEAD);
  CHECK(g_request.is_websocket);
  CHECK(strcmp(g_request.websocket_key, "dGhlIHNhbXBsZSBub25jZQ==") == 0);
  /* another version, no key, a key too long: no upgrade */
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
  };
  for(size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    CHECK(feed(bad[i], &used) == SC_HTTP_BAD);
  }
  CHECK(feed("PUT / HTTP/1.1\r\nContent-Length: 2147483647\r\n\r\n", &used) ==
        SC_HTTP_HEAD);
  CHECK(g_request.content_length == 2147483647u);
  /* a path over SC_HTTP_PATH_MAX: 400 */
  static char head[SC_HTTP_HEAD_MAX + 64];
  memset(head, 0, sizeof head);
  memcpy(head, "GET /", 5);
  memset(head + 5, 'p', SC_HTTP_PATH_MAX);
  strcat(head, " HTTP/1.1\r\n\r\n");
  CHECK(feed(head, &used) == SC_HTTP_BAD);
  /* a head over SC_HTTP_HEAD_MAX: 431, whole or in pieces */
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
  /* one that fits SC_HTTP_HEAD_MAX to the byte: read */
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
  /* pinned */
  const char* want =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
    "Content-Length: 12\r\nCache-Control: no-store\r\n"
    "Connection: keep-alive\r\n\r\n";
  CHECK(sc_http_format_head(&json, out, sizeof out) == (int32_t)strlen(want));
  CHECK(strcmp(out, want) == 0);
  /* an event stream: no length, it closes */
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
  /* a page file not modified; a redirect; gzip */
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
  /* chunked: no length, the connection kept (pinned) */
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
  /* too small: -1, empty */
  CHECK(sc_http_format_head(&json, out, 40) == -1 && out[0] == 0);
  CHECK(strcmp(sc_http_reason(431), "Request Header Fields Too Large") == 0);
  CHECK(strcmp(sc_http_reason(299), "Error") == 0);
}

int main(void) {
  test_browser_head();
  test_body_and_keep_alive();
  test_websocket();
  test_refusals();
  test_param();
  test_reply_head();
  return TEST_DONE();
}
