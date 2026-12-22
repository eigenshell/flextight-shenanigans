/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
static size_t g_read_piece_bytes;
static sc_conn g_conn;
static uint32_t g_blocks_held;
static bool g_is_out_of_memory;
static uint32_t g_reads;
static uint32_t g_routed;
static bool g_has_room_for_bodies;
static char g_body_memory[A_BODY_UNDER_THE_LIMIT_BYTES + 1];

static void* take_counted(void* context, size_t bytes) {
  (void)context;
  if(g_is_out_of_memory) return NULL;
  g_blocks_held++;
  return malloc(bytes);
}

static void give_back_counted(void* context, void* bytes) {
  (void)context;
  CHECK(bytes != NULL && g_blocks_held > 0);
  g_blocks_held--;
  free(bytes);
}

static bool has_the_client_sent_or_closed(void* context) {
  const client* from = context;
  return from->bytes_sent_so_far > from->read_at ||
         from->has_closed_after_sending;
}

static int32_t read_what_the_client_sent(void* context, char* bytes, size_t n) {
  client* from = context;
  g_reads++;
  size_t left = from->bytes_sent_so_far - from->read_at;
  if(left == 0)
    return from->has_closed_after_sending ? SC_CONN_PEER_CLOSED : SC_CONN_AGAIN;
  size_t taken = n < left ? n : left;
  if(g_read_piece_bytes > 0 && taken > g_read_piece_bytes)
    taken = g_read_piece_bytes;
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

static sc_conn_body_destination take_memory_or_say_no_room(
  const sc_conn_request* request, sc_api_reply* refusal) {
  size_t length = request->head->content_length;
  char* memory = NULL;
  if(g_has_room_for_bodies && length > 0) {
    CHECK(length < sizeof g_body_memory);
    memory = g_body_memory;
  }
  return sc_conn_body_in_memory_or_503(memory, length, refusal);
}

static sc_conn_body_destination refuse_bodies_over_the_limit(
  void* context, const sc_conn_request* request, sc_api_reply* refusal) {
  (void)context;
  if(request->head->content_length > BODY_LIMIT_BYTES)
    return sc_conn_refuse_the_body(refusal, 413, "body: too big");
  return take_memory_or_say_no_room(request, refusal);
}

static sc_conn_body_destination take_every_body(void* context,
                                                const sc_conn_request* request,
                                                sc_api_reply* refusal) {
  (void)context;
  return take_memory_or_say_no_room(request, refusal);
}

static void give_body_memory(void* context, char* body) {
  (void)context;
  (void)body;
}

static const sc_conn_config g_config_with_a_limit = {
  .route = route,
  .choose_the_body_destination = refuse_bodies_over_the_limit,
  .give_body_memory = give_body_memory,
  .memory = {take_counted, give_back_counted, NULL},
  .idle_close_ms = IDLE_CLOSE_MS,
};

static const sc_conn_config g_config_without_a_limit = {
  .route = route,
  .choose_the_body_destination = take_every_body,
  .give_body_memory = give_body_memory,
  .memory = {take_counted, give_back_counted, NULL},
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
  sc_conn_io io = {
    read_what_the_client_sent, write_to_the_client,           NULL,
    no_local_address,          has_the_client_sent_or_closed, &g_client};
  sc_conn_sizes sizes = {IN_BYTES, OUT_BYTES};
  sc_conn_begin(&g_conn, config, &io, &sizes, false, START_MS);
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

static void begin_two_gets_in_a_row(void) {
  static const char TWO_GETS[] =
    "GET /one HTTP/1.1\r\nHost: scanner\r\n\r\n"
    "GET /two HTTP/1.1\r\nHost: scanner\r\n\r\n";
  begin_a_post(&g_config_without_a_limit, 0, 0);
  memcpy(g_client.request, TWO_GETS, sizeof TWO_GETS);
  g_client.request_length = sizeof TWO_GETS - 1;
}

static void test_a_connection_between_requests_holds_no_memory(void) {
  begin_two_gets_in_a_row();
  uint32_t blocks_before = g_blocks_held;
  uint32_t reads_before = g_reads;
  step_at(START_MS);
  CHECK(g_blocks_held == blocks_before && g_reads == reads_before);
  g_client.bytes_sent_so_far = 10;
  step_at(START_MS);
  CHECK(g_blocks_held == blocks_before + 1 && g_routed == 0);
  g_client.bytes_sent_so_far = g_client.request_length;
  step_at(START_MS);
  CHECK(g_routed == 2);
  CHECK(g_conn.state == SC_CONN_HEAD && g_blocks_held == blocks_before);
  sc_conn_close(&g_conn);
}

static void test_a_request_waits_for_memory_and_is_then_answered(void) {
  begin_two_gets_in_a_row();
  g_client.bytes_sent_so_far = g_client.request_length;
  g_is_out_of_memory = true;
  step_at(START_MS);
  CHECK(g_routed == 0 && g_client.read_at == 0);
  CHECK(g_conn.state == SC_CONN_HEAD);
  g_is_out_of_memory = false;
  step_at(START_MS);
  CHECK(g_routed == 2);
  sc_conn_close(&g_conn);
}

static void test_a_reply_waits_for_memory_and_is_then_sent(void) {
  begin_two_gets_in_a_row();
  g_client.bytes_sent_so_far = g_client.request_length;
  sc_conn_input(&g_conn, START_MS);
  CHECK(g_conn.state == SC_CONN_REPLY);
  g_is_out_of_memory = true;
  sc_conn_output(&g_conn, START_MS);
  CHECK(g_client.reply_length == 0 && g_conn.state == SC_CONN_REPLY);
  g_is_out_of_memory = false;
  step_at(START_MS);
  CHECK(g_routed == 2 && status_of_the_reply() == 200);
  sc_conn_close(&g_conn);
}

static void test_closing_mid_request_gives_the_memory_back(void) {
  uint32_t blocks_before = g_blocks_held;
  begin_two_gets_in_a_row();
  g_client.bytes_sent_so_far = 10;
  step_at(START_MS);
  sc_conn_close(&g_conn);
  CHECK(g_blocks_held == blocks_before);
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

#define WRITTEN_BODY_BYTES 5000
#define WRITER_PATH "/to/the/writer"

typedef struct written_body {
  char bytes[WRITTEN_BODY_BYTES];
  size_t length;
  uint32_t adds;
  uint32_t finishes;
  uint32_t abandons;
  uint32_t choices;
} written_body;

static written_body g_written;

static void add_to_the_written_body(void* context, const char* bytes,
                                    size_t length) {
  written_body* body = context;
  CHECK(body->length + length <= sizeof body->bytes);
  if(body->length + length > sizeof body->bytes) return;
  memcpy(body->bytes + body->length, bytes, length);
  body->length += length;
  body->adds++;
}

static void finish_the_written_body(void* context,
                                    const sc_conn_request* request,
                                    sc_api_reply* reply) {
  written_body* body = context;
  CHECK(request->body_length == 0);
  body->finishes++;
  sc_api_reply_error(reply, 202, "written");
}

static void abandon_the_written_body(void* context) {
  written_body* body = context;
  body->abandons++;
}

static sc_conn_body_destination write_the_writer_path(
  void* context, const sc_conn_request* request, sc_api_reply* refusal) {
  (void)context;
  g_written.choices++;
  if(strcmp(request->head->decoded_path, WRITER_PATH) == 0) {
    sc_conn_body_writer writer = {add_to_the_written_body,
                                  finish_the_written_body,
                                  abandon_the_written_body, &g_written};
    return sc_conn_body_to(&writer);
  }
  return take_memory_or_say_no_room(request, refusal);
}

static const sc_conn_config g_config_with_a_writer = {
  .route = route,
  .choose_the_body_destination = write_the_writer_path,
  .give_body_memory = give_body_memory,
  .memory = {take_counted, give_back_counted, NULL},
  .idle_close_ms = IDLE_CLOSE_MS,
};

static char pattern_byte(size_t at) { return (char)('A' + at % 23); }

static size_t put_a_post(size_t at, const char* path, size_t body_length) {
  int head = snprintf(g_client.request + at, sizeof g_client.request - at,
                      "POST %s HTTP/1.1\r\nHost: scanner\r\n"
                      "Content-Length: %zu\r\n\r\n",
                      path, body_length);
  CHECK(head > 0);
  at += (size_t)head;
  for(size_t i = 0; i < body_length; i++)
    g_client.request[at + i] = pattern_byte(i);
  return at + body_length;
}

static void begin_posts_with_a_writer(void) {
  memset(&g_client, 0, sizeof g_client);
  memset(&g_written, 0, sizeof g_written);
  g_client.read_at_the_first_reply_byte = NOT_WRITTEN_YET;
  g_routed = 0;
  g_has_room_for_bodies = true;
  sc_conn_io io = {
    read_what_the_client_sent, write_to_the_client,           NULL,
    no_local_address,          has_the_client_sent_or_closed, &g_client};
  sc_conn_sizes sizes = {IN_BYTES, OUT_BYTES};
  sc_conn_begin(&g_conn, &g_config_with_a_writer, &io, &sizes, false, START_MS);
}

static bool is_the_written_body_the_pattern(size_t length) {
  if(g_written.length != length) return false;
  for(size_t i = 0; i < length; i++) {
    if(g_written.bytes[i] != pattern_byte(i)) return false;
  }
  return true;
}

static void test_a_writer_gets_the_body_in_pieces_of_any_size(void) {
  static const size_t PIECES[] = {1, 7, 100, 1023, 1024, 0};
  for(size_t i = 0; i < sizeof PIECES / sizeof PIECES[0]; i++) {
    begin_posts_with_a_writer();
    g_read_piece_bytes = PIECES[i];
    g_client.request_length = put_a_post(0, WRITER_PATH, WRITTEN_BODY_BYTES);
    g_client.bytes_sent_so_far = g_client.request_length;
    step_at(START_MS);
    CHECK(is_the_written_body_the_pattern(WRITTEN_BODY_BYTES));
    CHECK(g_written.finishes == 1 && g_written.abandons == 0);
    CHECK(g_routed == 0);
    CHECK(status_of_the_reply() == 202);
    CHECK(g_conn.state == SC_CONN_HEAD);
  }
  g_read_piece_bytes = 0;
}

static void test_the_next_request_gets_its_own_destination(void) {
  begin_posts_with_a_writer();
  size_t at = put_a_post(0, WRITER_PATH, WRITTEN_BODY_BYTES);
  at = put_a_post(at, "/to/memory", 10);
  g_client.request_length = at;
  g_client.bytes_sent_so_far = at;
  step_at(START_MS);
  CHECK(g_written.choices == 2);
  CHECK(g_written.finishes == 1 && g_written.abandons == 0);
  CHECK(is_the_written_body_the_pattern(WRITTEN_BODY_BYTES));
  CHECK(g_routed == 1);
  CHECK(strstr(g_client.reply, "HTTP/1.1 202") != NULL);
  CHECK(strstr(g_client.reply, "HTTP/1.1 200") != NULL);
}

static void test_a_body_cut_short_is_abandoned_exactly_once(void) {
  begin_posts_with_a_writer();
  g_client.request_length = put_a_post(0, WRITER_PATH, WRITTEN_BODY_BYTES);
  g_client.bytes_sent_so_far = g_client.request_length / 2;
  step_at(START_MS);
  CHECK(g_conn.state == SC_CONN_BODY);
  CHECK(g_written.abandons == 0);
  g_client.has_closed_after_sending = true;
  step_at(START_MS);
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(g_written.abandons == 1 && g_written.finishes == 0);
  sc_conn_close(&g_conn);
  CHECK(g_written.abandons == 1);
  CHECK(g_client.reply_length == 0);

  begin_posts_with_a_writer();
  g_client.request_length = put_a_post(0, WRITER_PATH, WRITTEN_BODY_BYTES);
  g_client.bytes_sent_so_far = g_client.request_length / 2;
  step_at(START_MS);
  step_at(START_MS + IDLE_CLOSE_MS);
  CHECK(g_conn.state == SC_CONN_CLOSED);
  CHECK(g_written.abandons == 1 && g_written.finishes == 0);
  CHECK(g_client.reply_length == 0);

  begin_posts_with_a_writer();
  g_client.request_length = put_a_post(0, WRITER_PATH, WRITTEN_BODY_BYTES);
  g_client.bytes_sent_so_far = g_client.request_length;
  g_client.has_closed_after_sending = true;
  step_at(START_MS);
  CHECK(g_written.finishes == 1 && g_written.abandons == 0);
}

int main(void) {
  test_a_connection_between_requests_holds_no_memory();
  test_a_request_waits_for_memory_and_is_then_answered();
  test_a_reply_waits_for_memory_and_is_then_sent();
  test_closing_mid_request_gives_the_memory_back();
  test_no_room_for_the_body_replies_503_then_drains_it();
  test_a_body_over_the_limit_replies_413_then_drains_it();
  test_a_refused_head_replies_then_drains();
  test_an_accepted_body_is_not_drained();
  test_the_drain_stops_at_its_byte_cap();
  test_the_drain_stops_at_its_timeout();
  test_a_writer_gets_the_body_in_pieces_of_any_size();
  test_the_next_request_gets_its_own_destination();
  test_a_body_cut_short_is_abandoned_exactly_once();
  return TEST_DONE();
}
