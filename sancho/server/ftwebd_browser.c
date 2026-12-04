/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control.h"
#include "ftwebd_core.h"
#include "http.h"
#include "loop.h"
#include "platform.h"
#include "sc_api.h"
#include "sc_conn.h"
#include "sc_fiber.h"
#include "sc_ws.h"

#define BROWSER_IMPORT(name) \
  __attribute__((import_module("ftwebd_browser"), import_name(name)))
#define BROWSER_EXPORT(name) __attribute__((export_name(name)))

#define STREAM_WAIT_MS 50
#define IDLE_WAIT_MS 1000
#define INPUT_FIRST_CAPACITY_BYTES 4096
#define INPUT_CAPACITY_MAX_BYTES (64u * 1024 * 1024)
#define SETUP_FLASH_FILE "setup_flash"
#define STATE_DIR "state"
#define WWW_DIR "www"

BROWSER_IMPORT("output")
void browser_output(int32_t id, const uint8_t* bytes, uint32_t length_bytes);

BROWSER_IMPORT("closed")
void browser_closed(int32_t id);

typedef struct browser_connection {
  int32_t id;
  bool is_begun;
  bool is_closed_by_page;
  uint8_t* input;
  uint32_t input_capacity_bytes;
  uint32_t input_start;
  uint32_t input_end;
  sc_conn http;
} browser_connection;

static browser_connection* g_connections[LOOP_CONNECTIONS_MAX];
static sc_conn_config g_http;
static bool g_has_tried_to_start;
static bool g_is_serving;
static bool g_has_sent_this_turn;

static uint32_t input_waiting_bytes(const browser_connection* connection) {
  return connection->input_end - connection->input_start;
}

static int32_t connection_read(void* context, char* bytes, size_t n) {
  browser_connection* connection = context;
  uint32_t waiting = input_waiting_bytes(connection);
  if(waiting == 0)
    return connection->is_closed_by_page ? SC_CONN_PEER_CLOSED : SC_CONN_AGAIN;
  uint32_t taken = n < waiting ? (uint32_t)n : waiting;
  if(taken > INT32_MAX) taken = INT32_MAX;
  memcpy(bytes, connection->input + connection->input_start, taken);
  connection->input_start += taken;
  if(connection->input_start == connection->input_end) {
    connection->input_start = 0;
    connection->input_end = 0;
  }
  return (int32_t)taken;
}

static int32_t connection_write(void* context, const char* bytes, size_t n) {
  browser_connection* connection = context;
  if(connection->is_closed_by_page) return SC_CONN_BROKEN;
  uint32_t sent = n < INT32_MAX ? (uint32_t)n : INT32_MAX;
  browser_output(connection->id, (const uint8_t*)bytes, sent);
  g_has_sent_this_turn = g_has_sent_this_turn || sent > 0;
  return (int32_t)sent;
}

static char* body_take(void* context, size_t length) {
  (void)context;
  return malloc(length + 1);
}

static void body_give(void* context, char* body) {
  (void)context;
  free(body);
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  return ftwebd_route(request, reply);
}

static void wake_the_loop(void* unused_context) {
  (void)unused_context;
  sc_fiber_wake_all();
}

static browser_connection* find_open(int32_t id) {
  if(id < 0 || id >= LOOP_CONNECTIONS_MAX) return NULL;
  browser_connection* connection = g_connections[id];
  if(connection == NULL || connection->is_closed_by_page) return NULL;
  return connection;
}

static void release(int32_t id) {
  browser_connection* connection = g_connections[id];
  if(connection->is_begun) sc_conn_close(&connection->http);
  free(connection->input);
  free(connection);
  g_connections[id] = NULL;
  browser_closed(id);
}

static void begin(browser_connection* connection, uint32_t now) {
  sc_conn_io io = {connection_read, connection_write, NULL, connection};
  sc_conn_begin(&connection->http, &g_http, &io, false, now);
  connection->is_begun = true;
}

static bool is_ready_for_input(const browser_connection* connection) {
  return input_waiting_bytes(connection) > 0 &&
         sc_conn_is_taking_input(&connection->http);
}

static void step(int32_t id, uint32_t now) {
  browser_connection* connection = g_connections[id];
  if(connection->is_closed_by_page) {
    release(id);
    return;
  }
  if(connection->is_begun == false) begin(connection, now);
  sc_conn* http = &connection->http;
  if(is_ready_for_input(connection)) sc_conn_input(http, now);
  if(http->state != SC_CONN_CLOSED) sc_conn_output(http, now);
  if(http->state != SC_CONN_CLOSED) sc_conn_close_if_stalled(http, now);
  if(http->state == SC_CONN_CLOSED) release(id);
}

static uint32_t ms_until_next_step(uint32_t ms_until_tick_due) {
  if(g_has_sent_this_turn) return 0;
  bool has_stream = false;
  for(int32_t id = 0; id < LOOP_CONNECTIONS_MAX; id++) {
    const browser_connection* connection = g_connections[id];
    if(connection == NULL) continue;
    if(connection->is_begun == false) return 0;
    if(connection->is_closed_by_page) return 0;
    if(is_ready_for_input(connection)) return 0;
    has_stream = has_stream || sc_conn_is_stream(&connection->http);
  }
  uint32_t wait_ms = has_stream ? STREAM_WAIT_MS : IDLE_WAIT_MS;
  return ms_until_tick_due < wait_ms ? ms_until_tick_due : wait_ms;
}

static void run_network_loop(void* unused_argument) {
  (void)unused_argument;
  memset(&g_http, 0, sizeof g_http);
  g_http.api = ftwebd_api();
  g_http.route = route;
  g_http.body_refusal_status_or_0 = http_check_length;
  g_http.take_body_memory_or_null = body_take;
  g_http.give_body_memory = body_give;
  g_http.websocket_reply = sc_ws_handshake_reply;
  g_http.idle_close_ms = LOOP_KEPT_CONNECTION_IDLE_MS;
  for(;;) {
    uint32_t now = control_now_ms();
    g_has_sent_this_turn = false;
    for(int32_t id = 0; id < LOOP_CONNECTIONS_MAX; id++) {
      if(g_connections[id] != NULL) step(id, now);
    }
    uint32_t wait_ms = ms_until_next_step(ftwebd_tick());
    uint32_t deadline_ms = sc_fiber_now_ms() + wait_ms;
    if(deadline_ms == UINT32_MAX) deadline_ms = UINT32_MAX - 1;
    sc_fiber_wait_until(deadline_ms);
  }
}

int mbedtls_hardware_poll(void* data, unsigned char* output, size_t length,
                          size_t* written_length) {
  (void)data;
  if(platform_read_random(output, length) != 0) return -1;
  *written_length = length;
  return 0;
}

BROWSER_EXPORT("ftwebd_browser_start")
int32_t ftwebd_browser_start(void) {
  if(g_has_tried_to_start) return -1;
  g_has_tried_to_start = true;
  setenv("FTIO_FAKE_DEVS", "micro-scan", 0);
  ftwebd_options options;
  memset(&options, 0, sizeof options);
  options.wake = wake_the_loop;
  options.www = WWW_DIR;
  options.state_dir = STATE_DIR;
  options.alive_ms = SC_SESSION_ALIVE_MS;
  options.ping_ms = SC_API_SOCKET_PING_MS;
  options.setup_flash_or_null = SETUP_FLASH_FILE;
  if(ftwebd_start_modules(&options) != 0) return -1;
  if(sc_fiber_start(run_network_loop, NULL) < 0) {
    fprintf(stderr, "ftwebd: cannot start the network loop\n");
    return -1;
  }
  if(ftwebd_start_queue() != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  g_is_serving = true;
  return 0;
}

BROWSER_EXPORT("ftwebd_browser_connection_open")
int32_t ftwebd_browser_connection_open(void) {
  if(g_is_serving == false) return -1;
  for(int32_t id = 0; id < LOOP_CONNECTIONS_MAX; id++) {
    if(g_connections[id] != NULL) continue;
    browser_connection* connection = calloc(1, sizeof *connection);
    if(connection == NULL) return -1;
    connection->id = id;
    g_connections[id] = connection;
    sc_fiber_wake_all();
    return id;
  }
  return -1;
}

static bool make_room(browser_connection* connection, uint32_t length_bytes) {
  if(input_waiting_bytes(connection) == 0) {
    connection->input_start = 0;
    connection->input_end = 0;
  }
  uint32_t room = connection->input_capacity_bytes - connection->input_end;
  if(room >= length_bytes) return true;
  uint32_t waiting = input_waiting_bytes(connection);
  if(waiting > 0 && connection->input_start > 0) {
    memmove(connection->input, connection->input + connection->input_start,
            waiting);
  }
  connection->input_start = 0;
  connection->input_end = waiting;
  if(connection->input_capacity_bytes - waiting >= length_bytes) return true;
  if(length_bytes > INPUT_CAPACITY_MAX_BYTES - waiting) return false;
  uint32_t needed = waiting + length_bytes;
  uint32_t capacity = connection->input_capacity_bytes;
  if(capacity < INPUT_FIRST_CAPACITY_BYTES)
    capacity = INPUT_FIRST_CAPACITY_BYTES;
  while(capacity < needed) {
    capacity = capacity > INPUT_CAPACITY_MAX_BYTES / 2
                 ? INPUT_CAPACITY_MAX_BYTES
                 : capacity * 2;
  }
  uint8_t* grown = realloc(connection->input, capacity);
  if(grown == NULL) return false;
  connection->input = grown;
  connection->input_capacity_bytes = capacity;
  return true;
}

BROWSER_EXPORT("ftwebd_browser_connection_input_space")
uint8_t* ftwebd_browser_connection_input_space(int32_t id,
                                               uint32_t length_bytes) {
  browser_connection* connection = find_open(id);
  if(connection == NULL || length_bytes == 0) return NULL;
  if(make_room(connection, length_bytes) == false) return NULL;
  return connection->input + connection->input_end;
}

BROWSER_EXPORT("ftwebd_browser_connection_input_added")
void ftwebd_browser_connection_input_added(int32_t id, uint32_t length_bytes) {
  browser_connection* connection = find_open(id);
  if(connection == NULL) return;
  uint32_t room = connection->input_capacity_bytes - connection->input_end;
  connection->input_end += length_bytes < room ? length_bytes : room;
  sc_fiber_wake_all();
}

BROWSER_EXPORT("ftwebd_browser_connection_close")
void ftwebd_browser_connection_close(int32_t id) {
  browser_connection* connection = find_open(id);
  if(connection == NULL) return;
  connection->is_closed_by_page = true;
  sc_fiber_wake_all();
}
