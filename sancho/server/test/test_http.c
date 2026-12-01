/* SPDX-License-Identifier: GPL-2.0-or-later */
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

static bool parse_whole_head_into(const char* text, http_req* r) {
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

static bool is_upgrade(const char* text) {
  http_req r;
  CHECK(parse_whole_head_into(text, &r));
  return r.is_websocket;
}

static void test_upgrade_fills_the_request(void) {
  http_req r;
  CHECK(
    parse_whole_head_into("GET /api/data?x=1 HTTP/1.1\r\nHost: x\r\n"
                          "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                          "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                          "Sec-WebSocket-Version: 13\r\n\r\n",
                          &r));
  CHECK(r.is_websocket && r.is_keep_alive);
  CHECK(strcmp(r.websocket_key, RFC_KEY) == 0);
  CHECK(strcmp(r.path, "/api/data") == 0 && strcmp(r.query, "x=1") == 0);
  CHECK(strcmp(r.target, "/api/data?x=1") == 0 && strcmp(r.host, "x") == 0);
  CHECK(r.body != NULL && r.body[0] == '\0' && r.body_length_bytes == 0);
}

static void test_upgrade_headers_in_any_case_and_connection_as_a_list(void) {
  CHECK(
    is_upgrade("GET /api/data HTTP/1.1\r\n"
               "upgrade: WebSocket\r\nconnection: keep-alive, Upgrade\r\n"
               "sec-websocket-key: " RFC_KEY "\r\n"
               "sec-websocket-version: 13\r\n\r\n"));
}

static void test_websocket_version_other_than_13_is_not_an_upgrade(void) {
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\n"
                   "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                   "Sec-WebSocket-Version: 8\r\n\r\n") == false);
}

static void test_upgrade_without_a_key_is_not_an_upgrade(void) {
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\n"
                   "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n") == false);
}

static void test_without_an_upgrade_header_is_not_an_upgrade(void) {
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n") == false);
}

static void test_connection_without_upgrade_is_not_an_upgrade(void) {
  CHECK(is_upgrade("GET /api/data HTTP/1.1\r\n"
                   "Upgrade: websocket\r\nConnection: keep-alive\r\n"
                   "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                   "Sec-WebSocket-Version: 13\r\n\r\n") == false);
}

static void test_plain_get_is_not_an_upgrade(void) {
  CHECK(is_upgrade("GET /api/status HTTP/1.1\r\n\r\n") == false);
}

static void test_body_limit_is_16_kib_on_other_routes(void) {
  CHECK(HTTP_BODY_MAX_BYTES == 16 * 1024);
  CHECK(http_check_length("/api/focusmap", HTTP_BODY_MAX_BYTES) == 0);
  CHECK(http_check_length("/api/focusmap", HTTP_BODY_MAX_BYTES + 1) == 413);
  CHECK(http_check_length("/setup/microcode/x", HTTP_BODY_MAX_BYTES + 1) ==
        413);
}

static void test_microcode_route_alone_takes_a_larger_body(void) {
  CHECK(http_check_length(HTTP_UPLOAD_PATH, HTTP_BODY_MAX_BYTES + 1) == 0);
  CHECK(http_check_length(HTTP_UPLOAD_PATH, HTTP_UPLOAD_BODY_MAX + 1) == 413);
}

static int32_t pull_all(sc_api_reply* reply, char* got, size_t capacity,
                        size_t* length) {
  static char out[16384];
  int32_t n;
  *length = 0;
  while((n = sc_api_reply_pull(reply, out, sizeof out)) > 0) {
    CHECK(*length + (size_t)n < capacity);
    memcpy(got + *length, out, (size_t)n);
    *length += (size_t)n;
  }
  got[*length] = 0;
  return n;
}

static size_t pull_whole_reply_returning_length(sc_api_reply* reply, char* got,
                                                size_t capacity) {
  size_t length;
  CHECK(pull_all(reply, got, capacity, &length) == SC_API_PULL_DONE);
  return length;
}

static char g_path[] = "/tmp/test_http_XXXXXX";
static char g_bytes[40000];
static sc_api_reply g_reply;
static char g_got[48000];

static void make_file(void) {
  snprintf(g_path, sizeof g_path, "/tmp/test_http_XXXXXX");
  int fd = mkstemp(g_path);
  CHECK(fd >= 0);
  for(size_t i = 0; i < sizeof g_bytes; i++) {
    g_bytes[i] = (char)('a' + i % 26);
  }
  CHECK(write(fd, g_bytes, sizeof g_bytes) == (ssize_t)sizeof g_bytes);
  close(fd);
  memset(&g_reply, 0, sizeof g_reply);
  g_reply.head.is_keep_alive = true;
}

static void test_file_reply_is_whole_and_no_store(void) {
  make_file();
  http_reply_file(&g_reply, g_path);
  size_t length =
    pull_whole_reply_returning_length(&g_reply, g_got, sizeof g_got);
  char* body = strstr(g_got, "\r\n\r\n");
  CHECK(body != NULL && strstr(g_got, "Content-Length: 40000\r\n") != NULL);
  CHECK(strstr(g_got, "Connection: keep-alive\r\n") != NULL);
  CHECK(strstr(g_got, "Cache-Control: no-store\r\n") != NULL);
  CHECK(length - (size_t)(body + 4 - g_got) == sizeof g_bytes);
  CHECK(memcmp(body + 4, g_bytes, sizeof g_bytes) == 0);
  unlink(g_path);
}

static void test_page_file_is_304_without_body_while_its_etag_matches(void) {
  make_file();
  http_reply_static(&g_reply, g_path, "");
  CHECK(g_reply.head.code == 200 && g_reply.head.etag != NULL);
  char etag[48];
  snprintf(etag, sizeof etag, "%s", g_reply.head.etag);
  sc_api_reply_end(&g_reply);
  http_reply_static(&g_reply, g_path, etag);
  size_t length =
    pull_whole_reply_returning_length(&g_reply, g_got, sizeof g_got);
  CHECK(strstr(g_got, "HTTP/1.1 304 Not Modified\r\n") == g_got);
  CHECK(strcmp(g_got + length - 4, "\r\n\r\n") == 0);
  unlink(g_path);
}

static void test_missing_file_is_404(void) {
  make_file();
  unlink(g_path);
  http_reply_file(&g_reply, g_path);
  CHECK(g_reply.head.code == 404);
}

static void test_file_that_grew_after_the_reply_began_is_cut_at_its_length(
  void) {
  make_file();
  http_reply_file(&g_reply, g_path);
  FILE* file = fopen(g_path, "ab");
  CHECK(file != NULL);
  fputs("grown", file);
  fclose(file);
  size_t length =
    pull_whole_reply_returning_length(&g_reply, g_got, sizeof g_got);
  char* body = strstr(g_got, "\r\n\r\n");
  CHECK(body != NULL);
  CHECK(length - (size_t)(body + 4 - g_got) == sizeof g_bytes);
  unlink(g_path);
}

static void test_file_that_shrank_after_the_reply_began_fails_it(void) {
  make_file();
  http_reply_file(&g_reply, g_path);
  CHECK(truncate(g_path, 10) == 0);
  size_t length;
  CHECK(pull_all(&g_reply, g_got, sizeof g_got, &length) == SC_API_PULL_FAILED);
  unlink(g_path);
}

int main(void) {
  test_upgrade_fills_the_request();
  test_upgrade_headers_in_any_case_and_connection_as_a_list();
  test_websocket_version_other_than_13_is_not_an_upgrade();
  test_upgrade_without_a_key_is_not_an_upgrade();
  test_without_an_upgrade_header_is_not_an_upgrade();
  test_connection_without_upgrade_is_not_an_upgrade();
  test_plain_get_is_not_an_upgrade();
  test_body_limit_is_16_kib_on_other_routes();
  test_microcode_route_alone_takes_a_larger_body();
  test_file_reply_is_whole_and_no_store();
  test_page_file_is_304_without_body_while_its_etag_matches();
  test_missing_file_is_404();
  test_file_that_grew_after_the_reply_began_is_cut_at_its_length();
  test_file_that_shrank_after_the_reply_began_fails_it();
  return TEST_DONE();
}
