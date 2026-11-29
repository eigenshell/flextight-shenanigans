/* SPDX-License-Identifier: GPL-2.0-or-later */
/* http.c: a parsed head as ftwebd's request (a WebSocket upgrade read
 * from its headers in any case, Connection a list as Firefox sends it;
 * requests that are not one), the body's limits (HTTP_BODY_MAX, the
 * microcode's route HTTP_UPLOAD_BODY_MAX), and a file as a reply pulled
 * whole, a missing one 404, a page file 304 while its ETag matches. The
 * connections are the loop's (tests/test_ftwebd.py). */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "http.h"
#include "sc_api_reply.h"
#include "sc_http.h"
#include "test/ftest.h"

#define RFC_KEY "dGhlIHNhbXBsZSBub25jZQ=="

/* text's head parsed and filled into *r; false: not a whole head */
static bool fill(const char* text, http_req* r) {
  static sc_http_parser parser;
  sc_http_request request;
  size_t used = 0;
  sc_http_reset(&parser);
  if(sc_http_feed(&parser, text, strlen(text), &used, &request) !=
     SC_HTTP_HEAD) {
    return false;
  }
  memset(r, 0, sizeof *r);
  http_fill_request(r, &request);
  return true;
}

/* text: whether it is an upgrade */
static bool is_upgrade(const char* text) {
  http_req r;
  CHECK(fill(text, &r));
  return r.is_websocket;
}

static void test_upgrade(void) {
  http_req r;
  CHECK(
    fill("GET /api/data?x=1 HTTP/1.1\r\nHost: x\r\n"
         "Upgrade: websocket\r\nConnection: Upgrade\r\n"
         "Sec-WebSocket-Key: " RFC_KEY "\r\n"
         "Sec-WebSocket-Version: 13\r\n\r\n",
         &r));
  CHECK(r.is_websocket && r.is_keep_alive);
  CHECK(strcmp(r.websocket_key, RFC_KEY) == 0);
  CHECK(strcmp(r.path, "/api/data") == 0 && strcmp(r.query, "x=1") == 0);
  CHECK(strcmp(r.target, "/api/data?x=1") == 0 && strcmp(r.host, "x") == 0);
  CHECK(r.body != NULL && r.body[0] == '\0' && r.nbody == 0);
  /* Firefox: Connection is a list; any case */
  CHECK(
    is_upgrade("GET /api/data HTTP/1.1\r\n"
               "upgrade: WebSocket\r\nconnection: keep-alive, Upgrade\r\n"
               "sec-websocket-key: " RFC_KEY "\r\n"
               "sec-websocket-version: 13\r\n\r\n"));
}

static void test_not_an_upgrade(void) {
  /* another version, no key, no Upgrade, Connection without upgrade */
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\n"
                   "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                   "Sec-WebSocket-Version: 8\r\n\r\n") == false);
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\n"
                   "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n") == false);
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n") == false);
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\n"
                   "Upgrade: websocket\r\nConnection: keep-alive\r\n"
                   "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n") == false);
  CHECK(is_upgrade("GET /api/status HTTP/1.1\r\n\r\n") == false);
}

static void test_body_limits(void) {
  CHECK(HTTP_BODY_MAX == 16 * 1024);
  CHECK(http_check_length("/api/focusmap", HTTP_BODY_MAX) == 0);
  CHECK(http_check_length("/api/focusmap", HTTP_BODY_MAX + 1) == 413);
  /* the microcode image: its route alone takes more */
  CHECK(http_check_length(HTTP_UPLOAD_PATH, HTTP_BODY_MAX + 1) == 0);
  CHECK(http_check_length(HTTP_UPLOAD_PATH, HTTP_UPLOAD_BODY_MAX + 1) == 413);
  CHECK(http_check_length("/setup/microcode/x", HTTP_BODY_MAX + 1) == 413);
}

/* the reply pulled whole into got (NUL-terminated); its length */
static size_t pull_whole(sc_api_reply* reply, char* got, size_t capacity) {
  static char out[16384];
  size_t length = 0;
  int32_t n;
  while((n = sc_api_reply_pull(reply, out, sizeof out)) > 0) {
    CHECK(length + (size_t)n < capacity);
    memcpy(got + length, out, (size_t)n);
    length += (size_t)n;
  }
  CHECK(n == SC_API_PULL_DONE);
  got[length] = 0;
  return length;
}

static void test_file_reply(void) {
  char path[] = "/tmp/test_http_XXXXXX";
  int fd = mkstemp(path);
  CHECK(fd >= 0);
  static char bytes[40000];
  for(size_t i = 0; i < sizeof bytes; i++) bytes[i] = (char)('a' + i % 26);
  CHECK(write(fd, bytes, sizeof bytes) == (ssize_t)sizeof bytes);
  close(fd);
  static sc_api_reply reply;
  static char got[48000];
  memset(&reply, 0, sizeof reply);
  reply.head.is_keep_alive = true;
  http_reply_file(&reply, path);
  size_t length = pull_whole(&reply, got, sizeof got);
  char* body = strstr(got, "\r\n\r\n");
  CHECK(body != NULL && strstr(got, "Content-Length: 40000\r\n") != NULL);
  CHECK(strstr(got, "Connection: keep-alive\r\n") != NULL);
  CHECK(strstr(got, "Cache-Control: no-store\r\n") != NULL);
  CHECK(length - (size_t)(body + 4 - got) == sizeof bytes);
  CHECK(memcmp(body + 4, bytes, sizeof bytes) == 0);
  /* a page file: its ETag; asked with it, 304 without a body */
  http_reply_static(&reply, path, "");
  CHECK(reply.head.code == 200 && reply.head.etag != NULL);
  char etag[48];
  snprintf(etag, sizeof etag, "%s", reply.head.etag);
  sc_api_reply_end(&reply);
  http_reply_static(&reply, path, etag);
  length = pull_whole(&reply, got, sizeof got);
  CHECK(strstr(got, "HTTP/1.1 304 Not Modified\r\n") == got);
  CHECK(strcmp(got + length - 4, "\r\n\r\n") == 0);
  /* a missing one: 404 */
  unlink(path);
  http_reply_file(&reply, path);
  CHECK(reply.head.code == 404);
}

int main(void) {
  test_upgrade();
  test_not_an_upgrade();
  test_body_limits();
  test_file_reply();
  return TEST_DONE();
}
