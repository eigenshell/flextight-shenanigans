/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_CONN_H
#define SC_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_http.h"

#define SC_CONN_AGAIN (-2)
#define SC_CONN_PEER_CLOSED 0
#define SC_CONN_BROKEN (-1)

#ifndef SC_CONN_IN_BYTES
#define SC_CONN_IN_BYTES 2048
#endif
#ifndef SC_CONN_OUT_BYTES
#define SC_CONN_OUT_BYTES 16384
#endif

typedef struct sc_conn_request {
  const sc_http_request* head;
  const char* body;
  size_t body_length;
  bool is_plain_http_on_https_port;
} sc_conn_request;

typedef sc_api_route_result sc_conn_route_function(
  void* context, const sc_conn_request* request, sc_api_reply* reply);

typedef struct sc_conn_config {
  sc_api* api;
  sc_conn_route_function* route;
  void* route_context;
  int (*body_refusal_status_or_0)(const char* path, uint64_t length);
  char* (*take_body_memory_or_null)(void* context, size_t length_without_nul);
  void (*give_body_memory)(void* context, char* body);
  void* body_context;
  /* around each call into the API (ftwebd's lock); NULL: nothing */
  void (*enter)(void);
  void (*leave)(void);
  /* the Upgrade's 101 for key into out (sc_ws_handshake_reply, under
   * whatever lock its crypto needs): its length, or -1 */
  int32_t (*websocket_reply)(const char* key, char* out, size_t capacity);
  uint32_t idle_close_ms;
} sc_conn_config;

typedef struct sc_conn_io {
  int32_t (*read)(void* context, char* b, size_t n);
  int32_t (*write)(void* context, const char* b, size_t n);
  void (*set_unacknowledged_data_timeout_or_null)(void* context, uint32_t ms);
  void* context;
} sc_conn_io;

typedef enum sc_conn_state {
  SC_CONN_HEAD,
  SC_CONN_BODY,
  SC_CONN_REPLY,
  SC_CONN_EVENTS_OPEN,
  SC_CONN_EVENTS,
  SC_CONN_SOCKET,
  SC_CONN_CLOSED
} sc_conn_state;

typedef struct sc_conn {
  const sc_conn_config* config;
  sc_conn_io io;
  sc_conn_state state;
  bool is_plain_http_on_https_port;
  uint32_t state_since_ms;
  uint32_t last_active_ms;
  bool has_asked_events;
  char in[SC_CONN_IN_BYTES];
  size_t in_at, in_n;
  sc_http_parser parser;
  sc_http_request request;
  char* body;
  size_t body_length, body_want;
  sc_api_reply reply;
  sc_api_socket* socket;
  char out[SC_CONN_OUT_BYTES];
  size_t out_at, out_n;
} sc_conn;

void sc_conn_begin(sc_conn* conn, const sc_conn_config* config,
                   const sc_conn_io* io, bool is_plain_http_on_https_port,
                   uint32_t now);

void sc_conn_input(sc_conn* conn, uint32_t now);

void sc_conn_output(sc_conn* conn, uint32_t now);

void sc_conn_close_if_stalled(sc_conn* conn, uint32_t now);

void sc_conn_close(sc_conn* conn);

bool sc_conn_is_taking_input(const sc_conn* conn);

bool sc_conn_is_stream(const sc_conn* conn);

bool sc_conn_is_idle(const sc_conn* conn);

bool sc_conn_has_output(const sc_conn* conn);

#endif
