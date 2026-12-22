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
#define SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_MS 2000
#define SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_BYTES (256u * 1024u)

typedef struct sc_conn_request {
  const sc_http_request* head;
  const char* body;
  size_t body_length;
  bool is_plain_http_on_https_port;
  uint32_t local_ipv4_network_order;
} sc_conn_request;

typedef sc_api_route_result sc_conn_route_function(
  void* context, const sc_conn_request* request, sc_api_reply* reply);

typedef struct sc_conn_body_writer {
  void (*add)(void* context, const char* bytes, size_t length);
  void (*finish)(void* context, const sc_conn_request* request,
                 sc_api_reply* reply);
  void (*abandon)(void* context);
  void* context;
} sc_conn_body_writer;

typedef enum sc_conn_body_place {
  SC_CONN_BODY_REFUSED,
  SC_CONN_BODY_IN_MEMORY,
  SC_CONN_BODY_TO_A_WRITER
} sc_conn_body_place;

typedef struct sc_conn_body_destination {
  sc_conn_body_place place;
  char* memory_of_the_length_and_a_nul_or_null;
  sc_conn_body_writer writer;
} sc_conn_body_destination;

typedef sc_conn_body_destination sc_conn_body_chooser(
  void* context, const sc_conn_request* request_without_its_body,
  sc_api_reply* refusal);

typedef struct sc_conn_memory {
  void* (*take_or_null)(void* context, size_t bytes);
  void (*give_back)(void* context, void* bytes);
  void* context;
} sc_conn_memory;

typedef struct sc_conn_config {
  sc_api* api;
  sc_conn_route_function* route;
  void* route_context;
  sc_conn_body_chooser* choose_the_body_destination;
  void (*give_body_memory)(void* context, char* body);
  void* body_context;
  sc_conn_memory memory;
  int32_t (*websocket_reply)(const char* key, char* out, size_t capacity);
  uint32_t idle_close_ms;
  uint32_t exchange_max_ms_or_0;
} sc_conn_config;

typedef struct sc_conn_io {
  int32_t (*read)(void* context, char* b, size_t n);
  int32_t (*write)(void* context, const char* b, size_t n);
  void (*set_unacknowledged_data_timeout_or_null)(void* context, uint32_t ms);
  uint32_t (*local_ipv4_network_order)(void* context);
  bool (*has_input_or_ended_or_null)(void* context);
  void* context;
} sc_conn_io;

typedef struct sc_conn_sizes {
  size_t in_bytes;
  size_t out_bytes;
} sc_conn_sizes;

typedef enum sc_conn_state {
  SC_CONN_HEAD,
  SC_CONN_BODY,
  SC_CONN_REPLY,
  SC_CONN_EVENTS_OPEN,
  SC_CONN_EVENTS,
  SC_CONN_SOCKET,
  SC_CONN_DRAIN_AFTER_A_REFUSAL,
  SC_CONN_CLOSED
} sc_conn_state;

typedef struct sc_conn_request_in_progress sc_conn_request_in_progress;

typedef struct sc_conn {
  const sc_conn_config* config;
  sc_conn_io io;
  sc_conn_state state;
  bool is_plain_http_on_https_port;
  uint32_t state_since_ms;
  uint32_t last_active_ms;
  bool has_asked_events;
  bool is_refused_before_the_body;
  size_t drained_bytes;
  sc_conn_sizes sizes;
  sc_conn_request_in_progress* incoming_or_null;
  char* body;
  size_t body_length, body_want;
  sc_conn_body_writer body_writer;
  bool is_writing_the_body;
  sc_api_reply reply;
  sc_api_socket* socket;
  char* out_or_null_when_all_is_sent;
  size_t out_at, out_n;
} sc_conn;

sc_conn_body_destination sc_conn_body_refused_as_replied(void);

sc_conn_body_destination sc_conn_refuse_the_body(sc_api_reply* refusal,
                                                 int code, const char* message);

sc_conn_body_destination sc_conn_body_in_memory_or_503(
  char* memory_of_the_length_and_a_nul_or_null, uint64_t length,
  sc_api_reply* refusal);

sc_conn_body_destination sc_conn_body_to(const sc_conn_body_writer* writer);

void sc_conn_begin(sc_conn* conn, const sc_conn_config* config,
                   const sc_conn_io* io, const sc_conn_sizes* sizes,
                   bool is_plain_http_on_https_port, uint32_t now);

void sc_conn_input(sc_conn* conn, uint32_t now);

void sc_conn_output(sc_conn* conn, uint32_t now);

void sc_conn_close_if_stalled(sc_conn* conn, uint32_t now);

void sc_conn_close(sc_conn* conn);

bool sc_conn_is_taking_input(const sc_conn* conn);

bool sc_conn_is_stream(const sc_conn* conn);

bool sc_conn_is_idle(const sc_conn* conn);

bool sc_conn_has_output(const sc_conn* conn);

#endif
