/* SPDX-License-Identifier: GPL-2.0-or-later */
/* http.c on a socket pair: a WebSocket upgrade read from its headers
 * (any case; Connection a list, as Firefox sends it), requests that are
 * not one, the body's limits (HTTP_BODY_MAX, the microcode's route
 * HTTP_UPLOAD_BODY_MAX), and receive_within: nothing yet, bytes, the
 * peer's close. */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "http.h"
#include "test/ftest.h"

#define RFC_KEY "dGhlIHNhbXBsZSBub25jZQ=="

/* request read by http_read from a fresh socket pair into *r; the
 * code http_read returned */
static int read_request(const char* request, http_req* r) {
  static http_conn connection;
  int pair[2];
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  connection.s = pair[0];
  connection.io = &http_plain_io;
  connection.tls = NULL;
  size_t length = strlen(request);
  CHECK(write(pair[1], request, length) == (ssize_t)length);
  memset(r, 0, sizeof *r);
  r->s = &connection;
  int code = http_read(r);
  close(pair[1]);
  close(pair[0]);
  return code;
}

/* request read: whether it is an upgrade */
static bool is_upgrade(const char* request) {
  http_req r;
  CHECK(read_request(request, &r) == 0);
  bool is_websocket = r.is_websocket;
  http_free(&r);
  return is_websocket;
}

static void test_upgrade(void) {
  http_req r;
  CHECK(read_request("GET /api/data HTTP/1.1\r\nHost: x\r\n"
                     "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: " RFC_KEY "\r\n"
                     "Sec-WebSocket-Version: 13\r\n\r\n",
                     &r) == 0);
  CHECK(r.is_websocket);
  CHECK(strcmp(r.websocket_key, RFC_KEY) == 0);
  CHECK(strcmp(r.path, "/api/data") == 0);
  http_free(&r);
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

/* a POST to path with a body of length bytes ('x'), read: its code */
static int post_body(const char* path, size_t length) {
  char head[160];
  int head_length = snprintf(head, sizeof head,
                             "POST %s HTTP/1.1\r\nContent-Length: %lu\r\n\r\n",
                             path, (unsigned long)length);
  CHECK(head_length > 0 && (size_t)head_length < sizeof head);
  /* safe: checked positive above */
  char* request = malloc((size_t)head_length + length + 1);
  CHECK(request != NULL);
  memcpy(request, head, (size_t)head_length);
  memset(request + head_length, 'x', length);
  request[head_length + length] = 0;
  http_req r;
  int code = read_request(request, &r);
  if(code == 0) CHECK(r.nbody == length);
  http_free(&r);
  free(request);
  return code;
}

static void test_body_limits(void) {
  CHECK(HTTP_BODY_MAX == 16 * 1024);
  CHECK(post_body("/api/focusmap", HTTP_BODY_MAX) == 0);
  CHECK(post_body("/api/focusmap", HTTP_BODY_MAX + 1) == 413);
  /* the microcode image: its route alone takes more */
  CHECK(post_body(HTTP_UPLOAD_PATH, HTTP_BODY_MAX + 1) == 0);
  CHECK(post_body(HTTP_UPLOAD_PATH, HTTP_UPLOAD_BODY_MAX + 1) == 413);
  CHECK(post_body("/setup/microcode/x", HTTP_BODY_MAX + 1) == 413);
}

static void test_receive_within(void) {
  int pair[2];
  char bytes[16];
  CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  http_conn connection = {pair[0], &http_plain_io, NULL};
  CHECK(connection.io->receive_within(&connection, bytes, sizeof bytes, 20) ==
        HTTP_NOTHING_YET);
  CHECK(write(pair[1], "ab", 2) == 2);
  CHECK(connection.io->receive_within(&connection, bytes, sizeof bytes, 1000) ==
        2);
  CHECK(memcmp(bytes, "ab", 2) == 0);
  close(pair[1]);
  CHECK(connection.io->receive_within(&connection, bytes, sizeof bytes, 1000) ==
        0);
  close(pair[0]);
}

int main(void) {
  test_upgrade();
  test_not_an_upgrade();
  test_body_limits();
  test_receive_within();
  return TEST_DONE();
}
