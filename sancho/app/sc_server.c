/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_server.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_conn.h"
#include "sc_net.h"
#include "sc_platform.h"
#include "sc_tls.h"

#define TLS_RECORD_TYPE_HANDSHAKE 0x16
#define ONE_BYTE_PEEKED 1
#define OLDEST_WAITER 0
#define NO_WAITER UINT32_MAX

typedef enum first_byte {
  FIRST_BYTE_NOT_YET,
  FIRST_BYTE_OF_TLS,
  FIRST_BYTE_OF_PLAIN_HTTP,
  FIRST_BYTE_NEVER_THE_PEER_LEFT,
  FIRST_BYTE_NEVER_BROKEN
} first_byte;

static bool g_is_session_shortage_said;

static bool is_a_failure_of_net(int32_t code) {
  return code < 0 && code != SC_NET_AGAIN;
}

static bool is_a_failure_of_tls(int32_t code) {
  return code < 0 && code != SC_TLS_AGAIN;
}

static void remember_when_broken(sc_server_slot* slot, bool is_broken) {
  if(is_broken) slot->is_broken = true;
}

static void remember_a_reply_begun(sc_server_slot* slot, int32_t sent) {
  if(sent > 0) slot->has_replied = true;
}

static void remember_a_request_byte(sc_server_slot* slot, int32_t got) {
  if(got > 0) slot->has_received_a_request_byte = true;
}

static int32_t send_tls_bytes(void* context, const uint8_t* bytes, size_t n) {
  sc_server_slot* slot = context;
  int32_t sent = slot->net->send(slot->net->context, slot->handle, bytes, n);
  remember_when_broken(slot, is_a_failure_of_net(sent));
  return sent == SC_NET_AGAIN ? SC_TLS_AGAIN : sent;
}

static int32_t receive_tls_bytes(void* context, uint8_t* bytes, size_t n) {
  sc_server_slot* slot = context;
  int32_t got = slot->net->receive(slot->net->context, slot->handle, bytes, n);
  remember_when_broken(slot, is_a_failure_of_net(got));
  return got == SC_NET_AGAIN ? SC_TLS_AGAIN : got;
}

static int32_t read_http_bytes(void* context, char* bytes, size_t n) {
  sc_server_slot* slot = context;
  if(slot->is_tls) {
    bool wants_write = false;
    int32_t got = sc_tls_session_read(&slot->tls, bytes, n, &wants_write);
    slot->is_tls_waiting_for_room_to_write = got == SC_TLS_AGAIN && wants_write;
    remember_when_broken(slot, is_a_failure_of_tls(got));
    remember_a_request_byte(slot, got);
    return got == SC_TLS_AGAIN ? SC_CONN_AGAIN : got;
  }
  int32_t got =
    slot->net->receive(slot->net->context, slot->handle, (uint8_t*)bytes, n);
  remember_when_broken(slot, is_a_failure_of_net(got));
  remember_a_request_byte(slot, got);
  return got == SC_NET_AGAIN ? SC_CONN_AGAIN : got;
}

static int32_t write_http_bytes(void* context, const char* bytes, size_t n) {
  sc_server_slot* slot = context;
  if(slot->is_tls) {
    bool wants_write = false;
    int32_t sent = sc_tls_session_write(&slot->tls, bytes, n, &wants_write);
    remember_when_broken(slot, is_a_failure_of_tls(sent));
    remember_a_reply_begun(slot, sent);
    return sent == SC_TLS_AGAIN ? SC_CONN_AGAIN : sent;
  }
  int32_t sent =
    slot->net->send(slot->net->context, slot->handle, (const uint8_t*)bytes, n);
  remember_when_broken(slot, is_a_failure_of_net(sent));
  remember_a_reply_begun(slot, sent);
  return sent == SC_NET_AGAIN ? SC_CONN_AGAIN : sent;
}

static void set_unacknowledged_data_timeout(void* context, uint32_t ms) {
  sc_server_slot* slot = context;
  slot->net->set_unacknowledged_data_timeout(slot->net->context, slot->handle,
                                             ms);
}

static uint32_t local_ipv4_network_order(void* context) {
  sc_server_slot* slot = context;
  return slot->net->local_ipv4_network_order(slot->net->context, slot->handle);
}

static void forget_the_slot(sc_server_slot* slot) {
  slot->phase = SC_SERVER_SLOT_FREE;
  slot->net = NULL;
  slot->handle = 0;
  slot->taken_ms = 0;
  slot->http_began_ms = 0;
  slot->lingering_until_ms = 0;
  slot->is_tls = false;
  slot->is_tls_waiting_for_room_to_write = false;
  slot->is_broken = false;
  slot->has_received_a_request_byte = false;
  slot->has_replied = false;
  memset(&slot->tls, 0, sizeof slot->tls);
}

static void close_slot(sc_server_slot* slot, bool is_graceful) {
  bool is_orderly = is_graceful && slot->is_broken == false;
  if(slot->phase == SC_SERVER_SLOT_HTTP) sc_conn_close(&slot->http);
  if(slot->is_tls) {
    bool is_close_notify_sent =
      is_orderly && slot->phase == SC_SERVER_SLOT_HTTP;
    sc_tls_session_end(&slot->tls, is_close_notify_sent);
  }
  slot->net->close(slot->net->context, slot->handle, is_orderly);
  forget_the_slot(slot);
}

static bool is_lingering(const sc_server_slot* slot) {
  return slot->phase == SC_SERVER_SLOT_LINGERING_UNTIL_THE_PEER_STOPS_SENDING;
}

static void close_after_the_peer_stops_sending(sc_server_slot* slot,
                                               uint32_t now) {
  if(slot->is_broken || slot->net->stop_sending_or_null == NULL) {
    close_slot(slot, true);
    return;
  }
  if(slot->phase == SC_SERVER_SLOT_HTTP) sc_conn_close(&slot->http);
  if(slot->is_tls) sc_tls_session_end(&slot->tls, true);
  slot->is_tls = false;
  slot->net->stop_sending_or_null(slot->net->context, slot->handle);
  slot->phase = SC_SERVER_SLOT_LINGERING_UNTIL_THE_PEER_STOPS_SENDING;
  slot->lingering_until_ms = now + SC_SERVER_LINGER_AFTER_A_GRACEFUL_CLOSE_MS;
}

static bool has_the_peer_stopped_sending(sc_server_slot* slot, char* discarded,
                                         size_t capacity) {
  for(uint32_t read = 0; read < SC_SERVER_LINGER_READS_PER_LOOK; read++) {
    int32_t got = slot->net->receive(slot->net->context, slot->handle,
                                     (uint8_t*)discarded, capacity);
    if(got == SC_NET_AGAIN) return false;
    if(got <= 0) return true;
  }
  return false;
}

static void close_if_too_slow_to_start(sc_server_slot* slot, uint32_t now) {
  if(now - slot->taken_ms >= SC_SERVER_FIRST_BYTE_AND_HANDSHAKE_MAX_MS)
    close_slot(slot, false);
}

static uint32_t index_of_a_slot_in_the_table(const sc_server_config* config,
                                             const sc_server_slot* slot) {
  return (uint32_t)(slot - config->slots);
}

static sc_conn_buffers buffers_of(const sc_server_config* config,
                                  const sc_server_slot* slot) {
  size_t index = index_of_a_slot_in_the_table(config, slot);
  sc_conn_buffers buffers = {
    config->in_buffers + index * config->in_bytes_per_slot,
    config->in_bytes_per_slot,
    config->out_buffers + index * config->out_bytes_per_slot,
    config->out_bytes_per_slot};
  return buffers;
}

static void begin_http(const sc_server* server, sc_server_slot* slot,
                       bool is_plain_http_on_https_port, uint32_t now) {
  sc_conn_io io = {read_http_bytes, write_http_bytes,
                   set_unacknowledged_data_timeout, local_ipv4_network_order,
                   slot};
  sc_conn_buffers buffers = buffers_of(server->config, slot);
  slot->phase = SC_SERVER_SLOT_HTTP;
  slot->http_began_ms = now;
  slot->is_tls_waiting_for_room_to_write = false;
  sc_conn_begin(&slot->http, server->config->connection, &io, &buffers,
                is_plain_http_on_https_port, now);
}

static first_byte classify_first_byte(int32_t peeked, uint8_t byte) {
  if(peeked == ONE_BYTE_PEEKED) {
    return byte == TLS_RECORD_TYPE_HANDSHAKE ? FIRST_BYTE_OF_TLS
                                             : FIRST_BYTE_OF_PLAIN_HTTP;
  }
  if(peeked == SC_NET_AGAIN) return FIRST_BYTE_NOT_YET;
  if(peeked == 0) return FIRST_BYTE_NEVER_THE_PEER_LEFT;
  return FIRST_BYTE_NEVER_BROKEN;
}

static void take_the_first_byte(const sc_server* server, sc_server_slot* slot,
                                uint32_t now) {
  uint8_t byte = 0;
  int32_t peeked =
    slot->net->peek_first_byte(slot->net->context, slot->handle, &byte);
  switch(classify_first_byte(peeked, byte)) {
    case FIRST_BYTE_NOT_YET:
      close_if_too_slow_to_start(slot, now);
      break;
    case FIRST_BYTE_OF_TLS:
      slot->phase = SC_SERVER_SLOT_HANDSHAKE;
      break;
    case FIRST_BYTE_OF_PLAIN_HTTP:
      sc_tls_session_end(&slot->tls, false);
      slot->is_tls = false;
      begin_http(server, slot, true, now);
      break;
    case FIRST_BYTE_NEVER_THE_PEER_LEFT:
      close_slot(slot, true);
      break;
    case FIRST_BYTE_NEVER_BROKEN:
      close_slot(slot, false);
      break;
  }
}

static bool is_drain_urgent(const sc_server* server) {
  if(server->is_drain_urgent_or_null == NULL) return false;
  return server->is_drain_urgent_or_null(server->drain_context);
}

static void shake_hands(const sc_server* server, sc_server_slot* slot,
                        uint32_t now) {
  bool wants_write = false;
  int32_t code =
    sc_tls_session_handshake(&slot->tls, is_drain_urgent(server), &wants_write);
  slot->is_tls_waiting_for_room_to_write = code == SC_TLS_AGAIN && wants_write;
  if(code == 0) {
    begin_http(server, slot, false, now);
    return;
  }
  if(code == SC_TLS_AGAIN) {
    close_if_too_slow_to_start(slot, now);
    return;
  }
  close_slot(slot, false);
}

static void step_http(sc_server_slot* slot, uint32_t now) {
  sc_conn_input(&slot->http, now);
  sc_conn_output(&slot->http, now);
  if(slot->http.state == SC_CONN_CLOSED) {
    close_after_the_peer_stops_sending(slot, now);
    return;
  }
  bool was_idle_between_requests = sc_conn_is_idle(&slot->http);
  sc_conn_close_if_stalled(&slot->http, now);
  if(slot->http.state == SC_CONN_CLOSED)
    close_slot(slot, was_idle_between_requests);
}

static void step_lingering(const sc_server* server, sc_server_slot* slot,
                           uint32_t now) {
  sc_conn_buffers buffers = buffers_of(server->config, slot);
  bool is_past_the_linger = (int32_t)(now - slot->lingering_until_ms) >= 0;
  if(has_the_peer_stopped_sending(slot, buffers.in, buffers.in_bytes) ||
     is_past_the_linger) {
    close_slot(slot, true);
  }
}

static void step_slot(const sc_server* server, sc_server_slot* slot,
                      uint32_t now) {
  if(slot->phase == SC_SERVER_SLOT_FIRST_BYTE_DECIDES_TLS_OR_PLAIN)
    take_the_first_byte(server, slot, now);
  if(slot->phase == SC_SERVER_SLOT_HANDSHAKE) shake_hands(server, slot, now);
  if(slot->phase == SC_SERVER_SLOT_HTTP) step_http(slot, now);
  if(is_lingering(slot)) {
    step_lingering(server, slot, now);
    return;
  }
  if(slot->phase != SC_SERVER_SLOT_FREE && slot->net->flush_or_null != NULL)
    slot->net->flush_or_null(slot->net->context, slot->handle);
}

static bool is_taking_input(const sc_server_slot* slot) {
  switch(slot->phase) {
    case SC_SERVER_SLOT_FREE:
      return false;
    case SC_SERVER_SLOT_FIRST_BYTE_DECIDES_TLS_OR_PLAIN:
    case SC_SERVER_SLOT_HANDSHAKE:
    case SC_SERVER_SLOT_LINGERING_UNTIL_THE_PEER_STOPS_SENDING:
      return true;
    case SC_SERVER_SLOT_HTTP:
      return sc_conn_is_taking_input(&slot->http);
  }
  return false;
}

static bool is_stream(const sc_server_slot* slot) {
  return slot->phase == SC_SERVER_SLOT_HTTP && sc_conn_is_stream(&slot->http);
}

static bool has_output(const sc_server_slot* slot) {
  return slot->phase == SC_SERVER_SLOT_HTTP && sc_conn_has_output(&slot->http);
}

static bool has_decrypted_input_the_net_cannot_see(const sc_server_slot* slot) {
  return slot->is_tls &&
         slot->phase == SC_SERVER_SLOT_HTTP &&
         is_taking_input(slot) &&
         sc_tls_session_has_pending(&slot->tls);
}

static bool is_starting(const sc_server_slot* slot) {
  return slot->phase == SC_SERVER_SLOT_FIRST_BYTE_DECIDES_TLS_OR_PLAIN ||
         slot->phase == SC_SERVER_SLOT_HANDSHAKE;
}

static bool is_busy(const sc_server_slot* slot) {
  return is_starting(slot) ||
         is_stream(slot) ||
         has_output(slot) ||
         has_decrypted_input_the_net_cannot_see(slot);
}

static bool has_nothing_to_read(const sc_server_slot* slot) {
  if(slot->is_tls && sc_tls_session_has_pending(&slot->tls)) return false;
  uint8_t byte = 0;
  return slot->net->peek_first_byte(slot->net->context, slot->handle, &byte) ==
         SC_NET_AGAIN;
}

static bool is_idle_after_a_reply(const sc_server_slot* slot) {
  if(slot->phase != SC_SERVER_SLOT_HTTP) return false;
  if(slot->has_replied == false) return false;
  if(sc_conn_is_idle(&slot->http) == false) return false;
  return has_nothing_to_read(slot);
}

static bool is_silent_long_enough_to_yield(const sc_server* server,
                                           const sc_server_slot* slot,
                                           uint32_t now) {
  if(slot->phase != SC_SERVER_SLOT_HTTP) return false;
  if(slot->has_received_a_request_byte || slot->has_replied) return false;
  if(now - slot->http_began_ms < server->config->silent_slot_yields_after_ms)
    return false;
  return has_nothing_to_read(slot);
}

static sc_server_slot* find_free_slot_or_null(const sc_server* server) {
  const sc_server_config* config = server->config;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    if(config->slots[index].phase == SC_SERVER_SLOT_FREE)
      return &config->slots[index];
  }
  for(uint32_t index = 0; index < config->slot_count; index++) {
    if(is_lingering(&config->slots[index])) return &config->slots[index];
  }
  return NULL;
}

static sc_server_slot* find_idle_slot_or_null(const sc_server* server) {
  const sc_server_config* config = server->config;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    if(is_idle_after_a_reply(&config->slots[index]))
      return &config->slots[index];
  }
  return NULL;
}

static sc_server_slot* find_silent_slot_or_null(const sc_server* server,
                                                uint32_t now) {
  const sc_server_config* config = server->config;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    if(is_silent_long_enough_to_yield(server, &config->slots[index], now))
      return &config->slots[index];
  }
  return NULL;
}

static void forget_the_waiter_at(sc_server* server, uint32_t index) {
  sc_net_handle* waiting = server->config->waiting;
  memmove(&waiting[index], &waiting[index + 1],
          (server->waiting_count - index - 1) * sizeof waiting[0]);
  server->waiting_count--;
}

static void say_once_that_sessions_wait_for_memory(const sc_server* server) {
  const sc_platform* platform = server->config->platform;
  if(g_is_session_shortage_said) return;
  g_is_session_shortage_said = true;
  if(platform != NULL)
    platform->log(platform->context, SC_SERVER_SESSION_SHORTAGE_LOG);
}

static bool has_sent_its_first_byte(const sc_net* net, sc_net_handle handle) {
  uint8_t byte = 0;
  return net->peek_first_byte(net->context, handle, &byte) == ONE_BYTE_PEEKED;
}

static uint32_t index_of_a_waiter_with_a_byte_or_none(const sc_server* server) {
  const sc_server_config* config = server->config;
  for(uint32_t index = 0; index < server->waiting_count; index++) {
    if(has_sent_its_first_byte(config->net, config->waiting[index]))
      return index;
  }
  return NO_WAITER;
}

static uint32_t index_of_the_waiter_to_admit(const sc_server* server) {
  if(server->config->is_tls) return OLDEST_WAITER;
  uint32_t waiter = index_of_a_waiter_with_a_byte_or_none(server);
  return waiter == NO_WAITER ? OLDEST_WAITER : waiter;
}

static bool take_a_waiter_into(sc_server* server, sc_server_slot* slot,
                               uint32_t waiter, uint32_t now) {
  const sc_server_config* config = server->config;
  forget_the_slot(slot);
  slot->net = config->net;
  slot->handle = config->waiting[waiter];
  slot->taken_ms = now;
  if(config->is_tls) {
    sc_tls_bio bio = {send_tls_bytes, receive_tls_bytes, slot};
    if(sc_tls_session_start(&slot->tls, &bio) != 0) {
      say_once_that_sessions_wait_for_memory(server);
      forget_the_slot(slot);
      return false;
    }
    g_is_session_shortage_said = false;
    slot->is_tls = true;
    slot->phase = SC_SERVER_SLOT_FIRST_BYTE_DECIDES_TLS_OR_PLAIN;
  } else {
    begin_http(server, slot, false, now);
  }
  forget_the_waiter_at(server, waiter);
  return true;
}

static void admit_the_waiters(sc_server* server, uint32_t now) {
  while(server->waiting_count > 0) {
    uint32_t waiter = index_of_the_waiter_to_admit(server);
    sc_server_slot* slot = find_free_slot_or_null(server);
    if(slot == NULL) slot = find_idle_slot_or_null(server);
    if(slot == NULL) {
      waiter = index_of_a_waiter_with_a_byte_or_none(server);
      if(waiter == NO_WAITER) return;
      slot = find_silent_slot_or_null(server, now);
    }
    if(slot == NULL) return;
    if(slot->phase != SC_SERVER_SLOT_FREE) close_slot(slot, true);
    if(take_a_waiter_into(server, slot, waiter, now) == false) return;
  }
}

static void forget_the_waiters_that_left(sc_server* server) {
  const sc_net* net = server->config->net;
  uint32_t index = 0;
  while(index < server->waiting_count) {
    sc_net_handle handle = server->config->waiting[index];
    uint8_t byte = 0;
    int32_t peeked = net->peek_first_byte(net->context, handle, &byte);
    if(peeked == ONE_BYTE_PEEKED || peeked == SC_NET_AGAIN) {
      index++;
      continue;
    }
    net->close(net->context, handle, peeked == 0);
    forget_the_waiter_at(server, index);
  }
}

static void take_the_accepted_connections(sc_server* server, uint32_t now) {
  const sc_server_config* config = server->config;
  const sc_net* net = config->net;
  sc_net_handle handle = 0;
  while(net->take_accepted_or_false(net->context, &handle)) {
    if(server->waiting_count == config->waiting_capacity)
      admit_the_waiters(server, now);
    if(server->waiting_count == config->waiting_capacity) {
      net->close(net->context, handle, false);
      continue;
    }
    config->waiting[server->waiting_count++] = handle;
  }
}

size_t sc_server_slot_bytes(void) { return sizeof(sc_server_slot); }

void sc_server_init(sc_server* server,
                    const sc_server_config* config_outliving_the_server) {
  server->config = config_outliving_the_server;
  server->waiting_count = 0;
  server->is_drain_urgent_or_null = NULL;
  server->drain_context = NULL;
  for(uint32_t index = 0; index < config_outliving_the_server->slot_count;
      index++) {
    forget_the_slot(&config_outliving_the_server->slots[index]);
  }
}

void sc_server_hold_full_handshakes_while(
  sc_server* server, sc_server_is_drain_urgent* is_drain_urgent,
  void* drain_context) {
  server->is_drain_urgent_or_null = is_drain_urgent;
  server->drain_context = drain_context;
}

bool sc_server_poll_is_busy(sc_server* server, uint32_t now_ms) {
  const sc_server_config* config = server->config;
  forget_the_waiters_that_left(server);
  take_the_accepted_connections(server, now_ms);
  admit_the_waiters(server, now_ms);
  bool is_any_busy = false;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    sc_server_slot* slot = &config->slots[index];
    if(slot->phase == SC_SERVER_SLOT_FREE) continue;
    step_slot(server, slot, now_ms);
    is_any_busy = is_any_busy || is_busy(slot);
  }
  return is_any_busy || server->waiting_count > 0;
}

uint32_t sc_server_ms_until_next_look(const sc_server* server) {
  const sc_server_config* config = server->config;
  uint32_t ms = server->waiting_count > 0 ? SC_SERVER_STREAM_LOOK_MS
                                          : SC_SERVER_IDLE_LOOK_MS;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    const sc_server_slot* slot = &config->slots[index];
    if(has_decrypted_input_the_net_cannot_see(slot))
      return SC_SERVER_LOOK_AT_ONCE_MS;
    if(is_stream(slot)) ms = SC_SERVER_STREAM_LOOK_MS;
  }
  return ms;
}

void sc_server_for_each_interest(const sc_server* server,
                                 void (*interest)(void* context,
                                                  sc_net_handle handle,
                                                  bool wants_read,
                                                  bool wants_write),
                                 void* context) {
  const sc_server_config* config = server->config;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    const sc_server_slot* slot = &config->slots[index];
    if(slot->phase == SC_SERVER_SLOT_FREE) continue;
    bool is_waiting_for_room = slot->is_tls_waiting_for_room_to_write;
    bool wants_read = is_taking_input(slot) && is_waiting_for_room == false;
    bool wants_write = has_output(slot) || is_waiting_for_room;
    interest(context, slot->handle, wants_read, wants_write);
  }
}

void sc_server_drop_handshakes(sc_server* server) {
  const sc_server_config* config = server->config;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    if(config->slots[index].phase == SC_SERVER_SLOT_HANDSHAKE)
      close_slot(&config->slots[index], false);
  }
}

uint32_t sc_server_connections_in_use(const sc_server* server) {
  const sc_server_config* config = server->config;
  uint32_t count = 0;
  for(uint32_t index = 0; index < config->slot_count; index++) {
    const sc_server_slot* slot = &config->slots[index];
    if(slot->phase != SC_SERVER_SLOT_FREE && is_lingering(slot) == false)
      count++;
  }
  return count;
}

uint32_t sc_server_connections_waiting(const sc_server* server) {
  return server->waiting_count;
}
