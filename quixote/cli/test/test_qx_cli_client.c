/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "qx_cli_client.h"
#include "test/ftest.h"

#define URL_BYTES 64
#define REQUEST_BYTES_MAX 4096
#define AN_ANSWER                                                         \
  "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " \
  "2\r\n\r\n{}"

typedef struct fake_server {
  int32_t listener;
  uint16_t port;
} fake_server;

static uint32_t g_idle_timeout_shortened_by = 1;

qx_cli_read_result __real_qx_cli_connection_read(
  qx_cli_connection* connection, uint8_t* buffer, size_t capacity,
  uint32_t idle_timeout_ms, qx_cli_stop_flag* stop_or_null, size_t* read_bytes,
  ft_err* error);
qx_cli_read_result __wrap_qx_cli_connection_read(
  qx_cli_connection* connection, uint8_t* buffer, size_t capacity,
  uint32_t idle_timeout_ms, qx_cli_stop_flag* stop_or_null, size_t* read_bytes,
  ft_err* error);

qx_cli_read_result __wrap_qx_cli_connection_read(
  qx_cli_connection* connection, uint8_t* buffer, size_t capacity,
  uint32_t idle_timeout_ms, qx_cli_stop_flag* stop_or_null, size_t* read_bytes,
  ft_err* error) {
  return __real_qx_cli_connection_read(
    connection, buffer, capacity, idle_timeout_ms / g_idle_timeout_shortened_by,
    stop_or_null, read_bytes, error);
}

static fake_server open_fake_server(void) {
  fake_server server = {socket(AF_INET, SOCK_STREAM, 0), 0};
  CHECK(server.listener >= 0);
  struct sockaddr_in where;
  memset(&where, 0, sizeof where);
  where.sin_family = AF_INET;
  where.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  CHECK(bind(server.listener, (struct sockaddr*)&where, sizeof where) == 0);
  CHECK(listen(server.listener, 4) == 0);
  socklen_t length = sizeof where;
  CHECK(getsockname(server.listener, (struct sockaddr*)&where, &length) == 0);
  server.port = ntohs(where.sin_port);
  return server;
}

static void set_up_client(const fake_server* server, qx_cli_client* client) {
  memset(client, 0, sizeof *client);
  char url[URL_BYTES];
  snprintf(url, sizeof url, "http://127.0.0.1:%u", (unsigned)server->port);
  ft_err error = {""};
  CHECK(qx_cli_address_parse(url, &client->address, &error) == 0);
}

static void write_text(int32_t socket_descriptor, const char* text) {
  size_t length = strlen(text);
  CHECK(write(socket_descriptor, text, length) == (ssize_t)length);
}

static int32_t keep_a_connection_open_by_answering_ahead(
  const fake_server* server, qx_cli_client* client) {
  ft_err error = {""};
  CHECK(qx_cli_client_open(client, &error) == QX_CLI_EXCHANGED);
  int32_t accepted = accept(server->listener, NULL, NULL);
  CHECK(accepted >= 0);
  write_text(accepted, AN_ANSWER);
  qx_cli_reply reply;
  CHECK(qx_cli_client_request(client, "GET", "/api/status", "", &reply,
                              &error) == QX_CLI_EXCHANGED);
  CHECK(reply.status_code == 200);
  qx_cli_reply_free(&reply);
  CHECK(client->connection.is_open);
  return accepted;
}

static size_t read_what_arrived(int32_t socket_descriptor, char* text,
                                size_t capacity) {
  int32_t flags = fcntl(socket_descriptor, F_GETFL);
  fcntl(socket_descriptor, F_SETFL, flags | O_NONBLOCK);
  ssize_t got = read(socket_descriptor, text, capacity - 1);
  size_t length = got > 0 ? (size_t)got : 0;
  text[length] = '\0';
  return length;
}

static size_t count_text(const char* text, const char* wanted) {
  size_t count = 0;
  for(const char* at = strstr(text, wanted); at != NULL;
      at = strstr(at + 1, wanted)) {
    count++;
  }
  return count;
}

static void test_a_slow_reply_is_not_sent_again(void) {
  fake_server server = open_fake_server();
  qx_cli_client client;
  set_up_client(&server, &client);
  int32_t accepted =
    keep_a_connection_open_by_answering_ahead(&server, &client);
  char text[REQUEST_BYTES_MAX];
  read_what_arrived(accepted, text, sizeof text);
  CHECK(count_text(text, "GET /api/status") == 1);

  ft_err error = {""};
  qx_cli_reply reply;
  g_idle_timeout_shortened_by = 1000;
  CHECK(qx_cli_client_send(&client, "POST", "/api/tasks", "", "{}", &reply,
                           &error) == QX_CLI_UNREACHABLE);
  g_idle_timeout_shortened_by = 1;
  CHECK(strstr(error.message, "nothing heard") != NULL);
  read_what_arrived(accepted, text, sizeof text);
  CHECK(count_text(text, "POST /api/tasks") == 1);
  int32_t flags = fcntl(server.listener, F_GETFL);
  fcntl(server.listener, F_SETFL, flags | O_NONBLOCK);
  int32_t second = accept(server.listener, NULL, NULL);
  if(second >= 0) {
    read_what_arrived(second, text, sizeof text);
    CHECK(count_text(text, "POST /api/tasks") == 0);
    close(second);
  }
  qx_cli_client_close(&client);
  close(accepted);
  close(server.listener);
}

static void* answer_the_next_connection(void* context) {
  const fake_server* server = context;
  int32_t accepted = accept(server->listener, NULL, NULL);
  CHECK(accepted >= 0);
  char text[REQUEST_BYTES_MAX] = "";
  size_t length = 0;
  while(strstr(text, "\r\n\r\n{}") == NULL) {
    ssize_t got = read(accepted, text + length, sizeof text - 1 - length);
    CHECK(got > 0);
    length += (size_t)got;
    text[length] = '\0';
  }
  CHECK(count_text(text, "POST /api/tasks") == 1);
  write_text(accepted, AN_ANSWER);
  close(accepted);
  return NULL;
}

static void test_a_stale_kept_connection_is_tried_again(void) {
  fake_server server = open_fake_server();
  qx_cli_client client;
  set_up_client(&server, &client);
  int32_t accepted =
    keep_a_connection_open_by_answering_ahead(&server, &client);
  close(accepted);
  pthread_t answerer;
  CHECK(pthread_create(&answerer, NULL, answer_the_next_connection, &server) ==
        0);

  ft_err error = {""};
  qx_cli_reply reply;
  CHECK(qx_cli_client_send(&client, "POST", "/api/tasks", "", "{}", &reply,
                           &error) == QX_CLI_EXCHANGED);
  CHECK(reply.status_code == 200);
  qx_cli_reply_free(&reply);
  CHECK(pthread_join(answerer, NULL) == 0);
  qx_cli_client_close(&client);
  close(server.listener);
}

int main(void) {
  signal(SIGPIPE, SIG_IGN);
  test_a_slow_reply_is_not_sent_again();
  test_a_stale_kept_connection_is_tried_again();
  return TEST_DONE();
}
