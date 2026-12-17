/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_conn.h"
#include "test/ftest.h"

#define START_MS 1000
#define TURNS_MAX 4096
#define IN_BYTES 1024
#define OUT_BYTES 1024
#define IDLE_CLOSE_MS 10000
#define BODY_LIMIT_BYTES 1024
#define A_BODY_UNDER_THE_LIMIT_BYTES 3000
#define A_BODY_FAR_OVER_THE_DRAIN_CAP_BYTES \
  (2 * SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_BYTES)
#define REQUEST_BYTES (A_BODY_FAR_OVER_THE_DRAIN_CAP_BYTES + 1024)
#define REPLY_BYTES 4096
#define BODY_BYTE 'b'
#define NOT_WRITTEN_YET SIZE_MAX

typedef char a_body_over_the_cap_still_fits_the_request
  [A_BODY_FAR_OVER_THE_DRAIN_CAP_BYTES < REQUEST_BYTES ? 1 : -1];

typedef struct client {
  char request[REQUEST_BYTES];
  size_t request_length;
  size_t head_length;
  size_t bytes_sent_so_far;
  size_t read_at;
  bool has_closed_after_sending;
  char reply[REPLY_BYTES];
  size_t reply_length;
  size_t read_at_the_first_reply_byte;
} client;

static client g_client;
static sc_conn g_conn;
static char g_in[IN_BYTES];
static char g_out[OUT_BYTES];
static uint32_t g_routed;
static bool g_has_room_for_bodies;
static char g_body_memory[A_BODY_UNDER_THE_LIMIT_BYTES + 1];

static int32_t read_what_the_client_sent(void* context, char* bytes, size_t n) {
  client* from = context;
  size_t left = from->bytes_sent_so_far - from->read_at;
  if(left == 0)
    return from->has_closed_after_sending ? SC_CONN_PEER_CLOSED : SC_CONN_AGAIN;
  size_t taken = n < left ? n : left;
  memcpy(bytes, from->request + from->read_at, taken);
  from->read_at += taken;
  return (int32_t)taken;
}

static int32_t write_to_the_client(void* context, const char* bytes, size_t n) {
  client* to = context;
  CHECK(to->reply_length + n < sizeof to->reply);
  if(to->read_at_the_first_reply_byte == NOT_WRITTEN_YET)
    to->read_at_the_first_reply_byte = to->read_at;
  memcpy(to->reply + to->reply_length, bytes, n);
  to->reply_length += n;
  to->reply[to->reply_length] = '\0';
  return (int32_t)n;
}

static uint32_t no_local_address(void* context) {
  (void)context;
  return 0;
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  (void)request;
  g_routed++;
  sc_api_reply_error(reply, 200, "routed");
  return SC_API_REPLIED;
}

static int refuse_bodies_over_the_limit(const char* path, uint64_t length) {
  (void)path;
  return length > BODY_LIMIT_BYTES ? 413 : 0;
}

static int refuse_no_body(const char* path, uint64_t length) {
  (void)path;
  (void)length;
  return 0;
}

static char* take_body_memory_or_null(void* context, size_t length) {
  (void)context;
  if(g_has_room_for_bodies == false) return NULL;
  CHECK(length < sizeof g_body_memory);
  return g_body_memory;
}

static void give_body_memory(void* context, char* body) {
  (void)context;
  (void)body;
}

static const sc_conn_config g_config_with_a_limit = {
  .route = route,
  .body_refusal_status_or_0 = refuse_bodies_over_the_limit,
  .body_refusal_message_or_null = "body: too big",
  .take_body_memory_or_null = take_body_memory_or_null,
  .give_body_memory = give_body_memory,
  .idle_close_ms = IDLE_CLOSE_MS,
};

static const sc_conn_config g_config_without_a_limit = {
  .route = route,
  .body_refusal_status_or_0 = refuse_no_body,
  .take_body_memory_or_null = take_body_memory_or_null,
  .give_body_memory = give_body_memory,
  .idle_close_ms = IDLE_CLOSE_MS,
};

static void begin_a_post(const sc_conn_config* config, size_t body_length,
                         size_t body_bytes_written) {
  memset(&g_client, 0, sizeof g_client);
  g_client.read_at_the_first_reply_byte = NOT_WRITTEN_YET;
  g_routed = 0;
  int head = snprintf(g_client.request, sizeof g_client.request,
                      "POST /setup/microcode HTTP/1.1\r\nHost: scanner\r\n"
                      "Content-Length: %zu\r\n\r\n",
                      body_length);
  CHECK(head > 0 && (size_t)head + body_bytes_written <= REQUEST_BYTES);
  memset(g_client.request + head, BODY_BYTE, body_bytes_written);
  g_client.head_length = (size_t)head;
  g_client.request_length = (size_t)head + body_bytes_written;
  sc_conn_io io = {read_what_the_client_sent, write_to_the_client, NULL,
                   no_local_address, &g_client};
  sc_conn_buffers buffers = {g_in, sizeof g_in, g_out, sizeof g_out};
  sc_conn_begin(&g_conn, config, &io, &buffers, false, START_MS);
}

static void step_at(uint32_t now_ms) {
  for(uint32_t turn = 0; turn < TURNS_MAX; turn++) {
    sc_conn_input(&g_conn, now_ms);
    sc_conn_output(&g_conn, now_ms);
    sc_conn_close_if_stalled(&g_conn, now_ms);
  }
}

static int status_of_the_reply(void) {
  int status = 0;
  CHECK(sscanf(g_client.reply, "HTTP/1.1 %d", &status) == 1);
  return status;
}

static void send_the_head_and_see_the_refusal(int status) {
  g_client.bytes_sent_so_far = g_client.head_length;
  step_at(START_MS);
  CHECK(status_of_the_reply() == status);
  CHECK(strstr(g_client.reply, "Connection: close\r\n") != NULL);
  CHECK(g_client.read_at_the_first_reply_byte == g_client.head_length);
  CHECK(g_conn.state == SC_CONN_DRAIN_AFTER_A_REFUSAL);
}

static void send_the_rest_then_close(void) {
  size_t reply_length = g_client.reply_length;
  g_client.bytes_sent_so_far = g_client.request_length;
  step_at(START_MS);
  CHECK(g_client.read_at == g_client.request_length);
  CHECK(g_conn.state == SC_CONN_DRAIN_AFTER_A_REFUSAL);
  g_client.has_closed_after_sending = true;
  step_at(START_MS);
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(g_client.reply_length == reply_length);
  CHECK(g_routed == 0);
}

static void test_no_room_for_the_body_replies_503_then_drains_it(void) {
  g_has_room_for_bodies = false;
  begin_a_post(&g_config_without_a_limit, A_BODY_UNDER_THE_LIMIT_BYTES,
               A_BODY_UNDER_THE_LIMIT_BYTES);
  send_the_head_and_see_the_refusal(503);
  CHECK(strstr(g_client.reply, "no room for the body now: try again") != NULL);
  send_the_rest_then_close();
}

static void test_a_body_over_the_limit_replies_413_then_drains_it(void) {
  g_has_room_for_bodies = true;
  begin_a_post(&g_config_with_a_limit, A_BODY_UNDER_THE_LIMIT_BYTES,
               A_BODY_UNDER_THE_LIMIT_BYTES);
  send_the_head_and_see_the_refusal(413);
  CHECK(strstr(g_client.reply, "body: too big") != NULL);
  send_the_rest_then_close();
}

static void test_a_refused_head_replies_then_drains(void) {
  g_has_room_for_bodies = true;
  begin_a_post(&g_config_without_a_limit, 0, 0);
  const char* chunked =
    "POST /setup/microcode HTTP/1.1\r\nHost: scanner\r\n"
    "Transfer-Encoding: chunked\r\n\r\n";
  size_t head = strlen(chunked);
  memcpy(g_client.request, chunked, head);
  memset(g_client.request + head, BODY_BYTE, A_BODY_UNDER_THE_LIMIT_BYTES);
  g_client.head_length = head;
  g_client.request_length = head + A_BODY_UNDER_THE_LIMIT_BYTES;
  send_the_head_and_see_the_refusal(400);
  send_the_rest_then_close();
}

static void test_an_accepted_body_is_not_drained(void) {
  g_has_room_for_bodies = true;
  begin_a_post(&g_config_with_a_limit, BODY_LIMIT_BYTES, BODY_LIMIT_BYTES);
  g_client.bytes_sent_so_far = g_client.request_length;
  step_at(START_MS);
  CHECK(g_routed == 1);
  CHECK(status_of_the_reply() == 200);
  CHECK(g_conn.state == SC_CONN_HEAD);
}

static void test_the_drain_stops_at_its_byte_cap(void) {
  g_has_room_for_bodies = true;
  begin_a_post(&g_config_with_a_limit, A_BODY_FAR_OVER_THE_DRAIN_CAP_BYTES,
               A_BODY_FAR_OVER_THE_DRAIN_CAP_BYTES);
  send_the_head_and_see_the_refusal(413);
  g_client.bytes_sent_so_far = g_client.request_length;
  step_at(START_MS);
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(g_client.read_at - g_client.head_length ==
        SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_BYTES);
  CHECK(g_client.read_at < g_client.request_length);
}

static void test_the_drain_stops_at_its_timeout(void) {
  g_has_room_for_bodies = true;
  begin_a_post(&g_config_with_a_limit, A_BODY_FAR_OVER_THE_DRAIN_CAP_BYTES,
               BODY_LIMIT_BYTES);
  send_the_head_and_see_the_refusal(413);
  step_at(START_MS + SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_MS - 1);
  CHECK(g_conn.state == SC_CONN_DRAIN_AFTER_A_REFUSAL);
  step_at(START_MS + SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_MS);
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(g_client.read_at == g_client.head_length);
}

int main(void) {
  test_no_room_for_the_body_replies_503_then_drains_it();
  test_a_body_over_the_limit_replies_413_then_drains_it();
  test_a_refused_head_replies_then_drains();
  test_an_accepted_body_is_not_drained();
  test_the_drain_stops_at_its_byte_cap();
  test_the_drain_stops_at_its_timeout();
  return TEST_DONE();
}
