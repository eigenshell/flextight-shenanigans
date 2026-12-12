/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SERVER_H
#define SC_SERVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_conn.h"
#include "sc_net.h"
#include "sc_platform.h"
#include "sc_tls.h"

#define SC_SERVER_FIRST_BYTE_AND_HANDSHAKE_MAX_MS 10000
#define SC_SERVER_STREAM_LOOK_MS 50
#define SC_SERVER_IDLE_LOOK_MS 1000
#define SC_SERVER_LOOK_AT_ONCE_MS 0
#define SC_SERVER_LINGER_AFTER_A_GRACEFUL_CLOSE_MS 2000
#define SC_SERVER_LINGER_READS_PER_LOOK 16
#define SC_SERVER_SESSION_SHORTAGE_LOG \
  "https: no memory for a TLS session: a connection waits"

typedef enum sc_server_slot_phase {
  SC_SERVER_SLOT_FREE,
  SC_SERVER_SLOT_FIRST_BYTE_DECIDES_TLS_OR_PLAIN,
  SC_SERVER_SLOT_HANDSHAKE,
  SC_SERVER_SLOT_HTTP,
  SC_SERVER_SLOT_LINGERING_UNTIL_THE_PEER_STOPS_SENDING
} sc_server_slot_phase;

typedef struct sc_server_slot sc_server_slot;

struct sc_server_slot {
  sc_server_slot_phase phase;
  const sc_net* net;
  sc_net_handle handle;
  uint32_t taken_ms;
  uint32_t http_began_ms;
  uint32_t lingering_until_ms;
  bool is_tls;
  bool is_tls_waiting_for_room_to_write;
  bool is_broken;
  bool has_received_a_request_byte;
  bool has_replied;
  sc_tls_session tls;
  sc_conn http;
};

typedef bool sc_server_is_drain_urgent(void* context);

typedef struct sc_server_config {
  const sc_net* net;
  const sc_conn_config* connection;
  bool is_tls;
  sc_server_slot* slots;
  uint32_t slot_count;
  sc_net_handle* waiting;
  uint32_t waiting_capacity;
  const sc_platform* platform;
  char* in_buffers;
  uint32_t in_bytes_per_slot;
  char* out_buffers;
  uint32_t out_bytes_per_slot;
  uint32_t silent_slot_yields_after_ms;
} sc_server_config;

typedef struct sc_server {
  const sc_server_config* config;
  uint32_t waiting_count;
  sc_server_is_drain_urgent* is_drain_urgent_or_null;
  void* drain_context;
} sc_server;

size_t sc_server_slot_bytes(void);

void sc_server_init(sc_server* server,
                    const sc_server_config* config_outliving_the_server);

void sc_server_hold_full_handshakes_while(
  sc_server* server, sc_server_is_drain_urgent* is_drain_urgent,
  void* drain_context);

bool sc_server_poll_is_busy(sc_server* server, uint32_t now_ms);

uint32_t sc_server_ms_until_next_look(const sc_server* server);

void sc_server_for_each_interest(const sc_server* server,
                                 void (*interest)(void* context,
                                                  sc_net_handle handle,
                                                  bool wants_read,
                                                  bool wants_write),
                                 void* context);

void sc_server_drop_handshakes(sc_server* server);

uint32_t sc_server_connections_in_use(const sc_server* server);

uint32_t sc_server_connections_waiting(const sc_server* server);

#endif
