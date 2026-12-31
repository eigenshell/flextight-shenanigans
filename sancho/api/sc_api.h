/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_API_H
#define SC_API_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api_reply.h"
#include "sc_caps.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_focusmap.h"
#include "sc_ledger.h"
#include "sc_platform.h"
#include "sc_queue.h"
#include "sc_session.h"
#include "sc_task.h"
#include "sc_ws.h"

#define SC_API_REASON_MAX 200
#define SC_API_WEDGE_RECORD_NAME "wedge.txt"
#define SC_API_DARK_LEVELS_NAME "darklevels"

typedef int32_t sc_api_check_file_function(void* context, const char* file_name,
                                           const char* text, size_t text_length,
                                           char reason[SC_API_REASON_MAX]);
typedef int32_t sc_api_store_file_function(void* context, const char* file_name,
                                           const char* text,
                                           size_t text_length);
typedef void sc_api_file_stored_function(void* context, const char* file_name);

typedef struct sc_api_config {
  sc_queue* queue;
  sc_ledger* ledger;
  sc_focusmap* focusmap;
  int32_t (*store_the_focus_map_now)(void);
  sc_events* events;
  const sc_platform* platform;
  uint32_t controller_alive_ms;
  const char* version;
  sc_api_check_file_function* check_file;
  void* check_context;
  sc_api_store_file_function* store_for_the_connected_scanner_or_null;
  sc_api_file_stored_function* after_storing_file_or_null;
  sc_data* data_ring;
  uint32_t data_socket_ping_ms;
  void (*on_no_page_alive_or_null)(void* context);
  void* no_page_alive_context;
} sc_api_config;

typedef struct sc_api_snapshot {
  sc_queue* queue;
  uint64_t revision;
  uint32_t boot;
  uint32_t last_task_id_written;
  uint32_t stage;
} sc_api_snapshot;

#define SC_API_EVENT_STREAMS 3
#define SC_API_HEARTBEATS_PER_ALIVE 3

struct sc_api;

#define SC_API_SOCKET_PING_MS 15000
#define SC_API_SOCKET_HELLO_MS 5000
#define SC_API_SOCKET_CLOSE_HANDSHAKE_WAIT_MS 1000
#define SC_API_GREETED_SOCKETS 1
#define SC_API_UNGREETED_SOCKETS 2
#define SC_API_CLOSING_SOCKETS 1
#define SC_API_DATA_SOCKETS \
  (SC_API_GREETED_SOCKETS + SC_API_UNGREETED_SOCKETS + SC_API_CLOSING_SOCKETS)
#define SC_API_SOCKET_PULL_MIN 512

#define SC_API_CLOSE_PRIVATE_USE_FIRST 4000
#define SC_API_CLOSE_PRIVATE_USE_LAST 4999
#define SC_API_CLOSE_REPLACED 4000
#define SC_API_CLOSE_BAD 4400
#define SC_API_CLOSE_NO_TOKEN 4401
#define SC_API_CLOSE_NOT_CONTROLLER 4403
#define SC_API_CLOSE_NO_TASK 4404
#define SC_API_CLOSE_RECORDS_GONE 4410
#define SC_API_CLOSE_BUSY 4503

#define SC_API_CLOSE_REASON_MAX 64
#define SC_API_CONTROL_PAYLOAD_MAX 125

typedef struct sc_api_socket {
  bool is_used;
  struct sc_api* api;
  sc_ws_reader reader;
  char token[SC_TOKEN_TEXT];
  bool has_hello;
  sc_caps_slot greeted_slot;
  sc_caps_slot ungreeted_slot;
  uint32_t task_id;
  uint32_t reader_number;
  uint32_t next_record_index;
  bool is_task_ended;
  uint32_t task_looked_ms;
  bool is_in_record;
  bool is_record_head_sent;
  uint32_t record_index;
  size_t record_length;
  size_t record_bytes_sent;
  uint32_t record_task;
  uint32_t record_reader;
  bool is_open_due;
  uint32_t due_open_task_id;
  uint32_t due_open_from_index;
  bool is_pong_due;
  uint8_t pong_payload[SC_API_CONTROL_PAYLOAD_MAX];
  size_t pong_length;
  bool is_ping_due;
  bool is_close_due;
  uint16_t close_code;
  char close_reason[SC_API_CLOSE_REASON_MAX];
  uint32_t pinged_ms;
  uint32_t heard_ms;
  uint32_t touched_ms;
  uint32_t upgraded_ms;
  uint32_t close_sent_ms;
  bool is_close_sent;
  bool is_close_heard;
  bool is_done;
} sc_api_socket;

typedef struct sc_api_events {
  bool is_used;
  struct sc_api* api;
  sc_caps_slot slot;
  bool is_controller;
  char token[SC_TOKEN_TEXT];
  sc_events_cursor cursor;
  bool is_in_queue_event;
  sc_api_snapshot snapshot;
  uint32_t last_sent_ms;
} sc_api_events;

typedef struct sc_api {
  sc_api_config config;
  sc_session session;
  uint32_t epoch;
  sc_task posted_task_parsed_off_the_stack;
  sc_caps caps;
  sc_api_events streams[SC_API_EVENT_STREAMS];
  sc_api_socket sockets[SC_API_DATA_SOCKETS];
  sc_ws_frame frame;
} sc_api;

typedef struct sc_api_request {
  const char* method;
  const char* decoded_path;
  const char* raw_query;
  const char* token;
  const char* if_none_match;
  const char* last_event_id;
  bool is_websocket;
  const char* body;
  size_t body_length;
} sc_api_request;

typedef enum sc_api_route_result {
  SC_API_REPLIED,
  SC_API_EVENTS,
  SC_API_DATA
} sc_api_route_result;

typedef enum sc_api_check {
  SC_API_CONTROLLER,
  SC_API_NO_TOKEN,
  SC_API_WRONG_TOKEN
} sc_api_check;

void sc_api_init(sc_api* api, const sc_api_config* config);

sc_api_route_result sc_api_route(sc_api* api, const sc_api_request* request,
                                 sc_api_reply* reply);

sc_api_check sc_api_touch(sc_api* api, const char* token);

bool sc_api_stream_opened(sc_api* api, const char* token);
void sc_api_stream_closed(sc_api* api, const char* token);

void sc_api_run_watchdog(sc_api* api);

uint32_t sc_api_alive_ms(const sc_api* api);

sc_api_socket* sc_api_socket_open(sc_api* api);

void sc_api_socket_received(sc_api_socket* socket, const uint8_t* bytes,
                            size_t n);

int32_t sc_api_socket_pull(sc_api_socket* socket, uint8_t* out,
                           size_t capacity);

void sc_api_socket_end(sc_api_socket* socket);

bool sc_api_open_events(sc_api* api, const sc_api_request* request,
                        uint32_t waited_ms, sc_api_reply* reply);

void sc_api_begin_snapshot(sc_api_snapshot* snapshot, sc_queue* queue,
                           uint64_t revision, uint32_t boot);

int32_t sc_api_next_snapshot(void* snapshot_state, char* out, size_t capacity);

void sc_api_reply_snapshot(sc_api_reply* reply, sc_queue* queue,
                           uint64_t revision, uint32_t boot);

#endif
