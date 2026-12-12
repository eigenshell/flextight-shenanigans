/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "net_browser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sc_fiber.h"
#include "sc_net.h"

#define BROWSER_IMPORT(name) \
  __attribute__((import_module("ftwebd_browser"), import_name(name)))
#define BROWSER_EXPORT(name) __attribute__((export_name(name)))

#define NO_CONNECTION (-1)
#define ONE_BYTE_PEEKED 1
#define PEER_CLOSED 0
#define BROKEN (-1)
#define NO_LOCAL_IPV4 0
#define INPUT_FIRST_CAPACITY_BYTES 4096
#define INPUT_CAPACITY_MAX_BYTES (64u * 1024 * 1024)

typedef char every_connection_id_fits_a_handle
  [NET_BROWSER_CONNECTIONS_MAX <= INT32_MAX ? 1 : -1];

BROWSER_IMPORT("output")
void browser_output(int32_t id, const uint8_t* bytes, uint32_t length_bytes);

BROWSER_IMPORT("closed")
void browser_closed(int32_t id);

typedef struct browser_connection {
  uint64_t opened_number;
  bool is_taken_by_the_server;
  bool is_closed_by_page;
  uint8_t* input;
  uint32_t input_capacity_bytes;
  uint32_t input_start;
  uint32_t input_end;
} browser_connection;

static browser_connection* g_connections[NET_BROWSER_CONNECTIONS_MAX];
static uint64_t g_opened_count;
static bool g_is_serving;

static sc_net_handle handle_of(int32_t non_negative_id) {
  return (sc_net_handle)non_negative_id;
}

static int32_t id_of(sc_net_handle handle) {
  if(handle >= NET_BROWSER_CONNECTIONS_MAX) return NO_CONNECTION;
  return (int32_t)handle;
}

static browser_connection* find_or_null(sc_net_handle handle) {
  int32_t id = id_of(handle);
  return id == NO_CONNECTION ? NULL : g_connections[id];
}

static browser_connection* find_open_or_null(int32_t id) {
  if(id < 0 || id >= NET_BROWSER_CONNECTIONS_MAX) return NULL;
  browser_connection* connection = g_connections[id];
  if(connection == NULL || connection->is_closed_by_page) return NULL;
  return connection;
}

static uint32_t input_waiting_bytes(const browser_connection* connection) {
  return connection->input_end - connection->input_start;
}

static bool is_older(const browser_connection* candidate,
                     const browser_connection* oldest_or_null) {
  if(oldest_or_null == NULL) return true;
  return candidate->opened_number < oldest_or_null->opened_number;
}

static bool take_accepted_or_false(void* context, sc_net_handle* handle_out) {
  (void)context;
  int32_t oldest_id = NO_CONNECTION;
  for(int32_t id = 0; id < NET_BROWSER_CONNECTIONS_MAX; id++) {
    const browser_connection* connection = g_connections[id];
    if(connection == NULL || connection->is_taken_by_the_server) continue;
    const browser_connection* oldest =
      oldest_id == NO_CONNECTION ? NULL : g_connections[oldest_id];
    if(is_older(connection, oldest)) oldest_id = id;
  }
  if(oldest_id == NO_CONNECTION) return false;
  g_connections[oldest_id]->is_taken_by_the_server = true;
  *handle_out = handle_of(oldest_id);
  return true;
}

static int32_t peek_first_byte(void* context, sc_net_handle handle,
                               uint8_t* byte_out) {
  (void)context;
  const browser_connection* connection = find_or_null(handle);
  if(connection == NULL) return BROKEN;
  if(input_waiting_bytes(connection) > 0) {
    *byte_out = connection->input[connection->input_start];
    return ONE_BYTE_PEEKED;
  }
  return connection->is_closed_by_page ? PEER_CLOSED : SC_NET_AGAIN;
}

static int32_t receive(void* context, sc_net_handle handle, uint8_t* bytes,
                       size_t n) {
  (void)context;
  browser_connection* connection = find_or_null(handle);
  if(connection == NULL) return BROKEN;
  uint32_t waiting = input_waiting_bytes(connection);
  if(waiting == 0)
    return connection->is_closed_by_page ? PEER_CLOSED : SC_NET_AGAIN;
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

static int32_t send_bytes(void* context, sc_net_handle handle,
                          const uint8_t* bytes, size_t n) {
  (void)context;
  const browser_connection* connection = find_or_null(handle);
  if(connection == NULL || connection->is_closed_by_page) return BROKEN;
  uint32_t sent = n < INT32_MAX ? (uint32_t)n : INT32_MAX;
  browser_output(id_of(handle), bytes, sent);
  return (int32_t)sent;
}

static void keep_no_timer_the_bridge_holds_nothing_unacknowledged(
  void* context, sc_net_handle handle, uint32_t ms) {
  (void)context;
  (void)handle;
  (void)ms;
}

static uint32_t no_local_ipv4_in_a_browser(void* context,
                                           sc_net_handle handle) {
  (void)context;
  (void)handle;
  return NO_LOCAL_IPV4;
}

static void flush_nothing_each_output_is_posted_at_once(void* context,
                                                        sc_net_handle handle) {
  (void)context;
  (void)handle;
}

static void release(void* context, sc_net_handle handle, bool is_graceful) {
  (void)context;
  (void)is_graceful;
  int32_t id = id_of(handle);
  if(id == NO_CONNECTION || g_connections[id] == NULL) return;
  free(g_connections[id]->input);
  free(g_connections[id]);
  g_connections[id] = NULL;
  browser_closed(id);
}

sc_net net_browser_interface(void) {
  sc_net interface = {
    .context = NULL,
    .take_accepted_or_false = take_accepted_or_false,
    .peek_first_byte = peek_first_byte,
    .receive = receive,
    .send = send_bytes,
    .set_unacknowledged_data_timeout =
      keep_no_timer_the_bridge_holds_nothing_unacknowledged,
    .local_ipv4_network_order = no_local_ipv4_in_a_browser,
    .flush_or_null = flush_nothing_each_output_is_posted_at_once,
    .close = release,
  };
  return interface;
}

void net_browser_start_serving(void) { g_is_serving = true; }

bool net_browser_is_ready(sc_net_handle handle, bool wants_read,
                          bool wants_write) {
  const browser_connection* connection = find_or_null(handle);
  if(connection == NULL) return false;
  bool has_something_to_read =
    input_waiting_bytes(connection) > 0 || connection->is_closed_by_page;
  return wants_write || (wants_read && has_something_to_read);
}

BROWSER_EXPORT("ftwebd_browser_connection_open")
int32_t ftwebd_browser_connection_open(void) {
  if(g_is_serving == false) return NO_CONNECTION;
  for(int32_t id = 0; id < NET_BROWSER_CONNECTIONS_MAX; id++) {
    if(g_connections[id] != NULL) continue;
    browser_connection* connection = calloc(1, sizeof *connection);
    if(connection == NULL) return NO_CONNECTION;
    connection->opened_number = g_opened_count++;
    g_connections[id] = connection;
    sc_fiber_wake_all();
    return id;
  }
  return NO_CONNECTION;
}

static uint32_t grown_capacity(uint32_t capacity, uint32_t needed) {
  if(capacity < INPUT_FIRST_CAPACITY_BYTES)
    capacity = INPUT_FIRST_CAPACITY_BYTES;
  while(capacity < needed) {
    capacity = capacity > INPUT_CAPACITY_MAX_BYTES / 2
                 ? INPUT_CAPACITY_MAX_BYTES
                 : capacity * 2;
  }
  return capacity;
}

static bool make_room(browser_connection* connection, uint32_t length_bytes) {
  uint32_t waiting = input_waiting_bytes(connection);
  if(connection->input_capacity_bytes - connection->input_end >= length_bytes)
    return true;
  if(waiting > 0 && connection->input_start > 0) {
    memmove(connection->input, connection->input + connection->input_start,
            waiting);
  }
  connection->input_start = 0;
  connection->input_end = waiting;
  if(connection->input_capacity_bytes - waiting >= length_bytes) return true;
  if(length_bytes > INPUT_CAPACITY_MAX_BYTES - waiting) return false;
  uint32_t capacity =
    grown_capacity(connection->input_capacity_bytes, waiting + length_bytes);
  uint8_t* grown = realloc(connection->input, capacity);
  if(grown == NULL) return false;
  connection->input = grown;
  connection->input_capacity_bytes = capacity;
  return true;
}

BROWSER_EXPORT("ftwebd_browser_connection_input_space")
uint8_t* ftwebd_browser_connection_input_space(int32_t id,
                                               uint32_t length_bytes) {
  browser_connection* connection = find_open_or_null(id);
  if(connection == NULL || length_bytes == 0) return NULL;
  if(make_room(connection, length_bytes) == false) return NULL;
  return connection->input + connection->input_end;
}

BROWSER_EXPORT("ftwebd_browser_connection_input_added")
void ftwebd_browser_connection_input_added(int32_t id, uint32_t length_bytes) {
  browser_connection* connection = find_open_or_null(id);
  if(connection == NULL) return;
  uint32_t room = connection->input_capacity_bytes - connection->input_end;
  connection->input_end += length_bytes < room ? length_bytes : room;
  sc_fiber_wake_all();
}

BROWSER_EXPORT("ftwebd_browser_connection_close")
void ftwebd_browser_connection_close(int32_t id) {
  browser_connection* connection = find_open_or_null(id);
  if(connection == NULL) return;
  connection->is_closed_by_page = true;
  sc_fiber_wake_all();
}
