/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_conn.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_http.h"
#include "sc_ws.h"

struct sc_conn_request_in_progress {
  sc_http_parser parser;
  sc_http_request request;
  size_t in_at, in_n;
  char in[];
};

static void* take_memory_or_null(const sc_conn* conn, size_t bytes) {
  const sc_conn_memory* memory = &conn->config->memory;
  return memory->take_or_null(memory->context, bytes);
}

static void give_back_memory(const sc_conn* conn, void* bytes_or_null) {
  const sc_conn_memory* memory = &conn->config->memory;
  if(bytes_or_null == NULL) return;
  memory->give_back(memory->context, bytes_or_null);
}

static bool is_input_left(const sc_conn* conn) {
  const sc_conn_request_in_progress* incoming = conn->incoming_or_null;
  return incoming != NULL && incoming->in_at < incoming->in_n;
}

static void forget_the_request(sc_conn* conn) {
  give_back_memory(conn, conn->incoming_or_null);
  conn->incoming_or_null = NULL;
}

static void forget_the_request_unless_the_next_one_follows_it(sc_conn* conn) {
  if(is_input_left(conn) == false) forget_the_request(conn);
}

static void clear_for_the_next_request(sc_conn_request_in_progress* incoming) {
  sc_http_reset(&incoming->parser);
  memset(&incoming->request, 0, sizeof incoming->request);
}

static bool hold_a_request_or_wait_for_memory(sc_conn* conn) {
  if(conn->incoming_or_null != NULL) return true;
  sc_conn_request_in_progress* incoming =
    take_memory_or_null(conn, sizeof *incoming + conn->sizes.in_bytes);
  if(incoming == NULL) return false;
  clear_for_the_next_request(incoming);
  incoming->in_at = 0;
  incoming->in_n = 0;
  conn->incoming_or_null = incoming;
  return true;
}

static void forget_the_output(sc_conn* conn) {
  give_back_memory(conn, conn->out_or_null_when_all_is_sent);
  conn->out_or_null_when_all_is_sent = NULL;
  conn->out_at = 0;
  conn->out_n = 0;
}

static bool hold_output_or_wait_for_memory(sc_conn* conn) {
  if(conn->out_or_null_when_all_is_sent == NULL) {
    conn->out_or_null_when_all_is_sent =
      take_memory_or_null(conn, conn->sizes.out_bytes);
  }
  return conn->out_or_null_when_all_is_sent != NULL;
}

static void give_body(sc_conn* conn) {
  if(conn->body != NULL)
    conn->config->give_body_memory(conn->config->body_context, conn->body);
  conn->body = NULL;
  conn->body_length = 0;
  conn->body_want = 0;
}

#define DRAIN_READ_BYTES 1024
#define NO_ROOM_FOR_THE_BODY_MESSAGE "no room for the body now: try again"

static void abandon_the_body_writer_once(sc_conn* conn) {
  if(conn->is_writing_the_body == false) return;
  conn->is_writing_the_body = false;
  conn->body_writer.abandon(conn->body_writer.context);
}

void sc_conn_close(sc_conn* conn) {
  if(conn->state == SC_CONN_CLOSED) return;
  sc_api_reply_end(&conn->reply);
  if(conn->socket != NULL) sc_api_socket_end(conn->socket);
  conn->socket = NULL;
  abandon_the_body_writer_once(conn);
  give_body(conn);
  forget_the_request(conn);
  forget_the_output(conn);
  conn->state = SC_CONN_CLOSED;
}

static bool flush_pending_bytes(sc_conn* conn, uint32_t now) {
  while(conn->out_at < conn->out_n) {
    int32_t sent = conn->io.write(
      conn->io.context, conn->out_or_null_when_all_is_sent + conn->out_at,
      conn->out_n - conn->out_at);
    if(sent == SC_CONN_AGAIN) return true;
    if(sent <= 0) return false;
    conn->out_at += (size_t)sent;
    conn->last_active_ms = now;
  }
  conn->out_at = 0;
  conn->out_n = 0;
  return true;
}

static void set_unacknowledged_data_timeout(sc_conn* conn, uint32_t ms) {
  if(conn->io.set_unacknowledged_data_timeout_or_null != NULL) {
    conn->io.set_unacknowledged_data_timeout_or_null(conn->io.context, ms);
  }
}

static void refuse(sc_conn* conn, int code, const char* message) {
  conn->reply.head.is_keep_alive = false;
  sc_api_reply_error(&conn->reply, code, message);
  conn->state = SC_CONN_REPLY;
}

static void refuse_before_the_body(sc_conn* conn, int code,
                                   const char* message) {
  refuse(conn, code, message);
  conn->is_refused_before_the_body = true;
}

static void refuse_with_the_chosen_reply(sc_conn* conn) {
  conn->reply.head.is_keep_alive = false;
  conn->state = SC_CONN_REPLY;
  conn->is_refused_before_the_body = true;
}

sc_conn_body_destination sc_conn_body_refused_as_replied(void) {
  sc_conn_body_destination refused;
  memset(&refused, 0, sizeof refused);
  refused.place = SC_CONN_BODY_REFUSED;
  return refused;
}

sc_conn_body_destination sc_conn_refuse_the_body(sc_api_reply* refusal,
                                                 int code,
                                                 const char* message) {
  sc_api_reply_error(refusal, code, message);
  return sc_conn_body_refused_as_replied();
}

sc_conn_body_destination sc_conn_body_in_memory_or_503(
  char* memory_of_the_length_and_a_nul_or_null, uint64_t length,
  sc_api_reply* refusal) {
  if(length > 0 && memory_of_the_length_and_a_nul_or_null == NULL)
    return sc_conn_refuse_the_body(refusal, 503, NO_ROOM_FOR_THE_BODY_MESSAGE);
  sc_conn_body_destination in_memory;
  memset(&in_memory, 0, sizeof in_memory);
  in_memory.place = SC_CONN_BODY_IN_MEMORY;
  in_memory.memory_of_the_length_and_a_nul_or_null =
    memory_of_the_length_and_a_nul_or_null;
  return in_memory;
}

sc_conn_body_destination sc_conn_body_to(const sc_conn_body_writer* writer) {
  sc_conn_body_destination to_the_writer;
  memset(&to_the_writer, 0, sizeof to_the_writer);
  to_the_writer.place = SC_CONN_BODY_TO_A_WRITER;
  to_the_writer.writer = *writer;
  return to_the_writer;
}

static void begin_head(sc_conn* conn, uint32_t now) {
  conn->state = SC_CONN_HEAD;
  forget_the_request_unless_the_next_one_follows_it(conn);
  if(conn->incoming_or_null != NULL)
    clear_for_the_next_request(conn->incoming_or_null);
  conn->is_refused_before_the_body = false;
  conn->state_since_ms = now;
  conn->last_active_ms = now;
}

static sc_api_request api_request(const sc_conn* conn) {
  const sc_http_request* head = &conn->incoming_or_null->request;
  sc_api_request request = {
    head->method,        head->decoded_path,
    head->raw_query,     head->token,
    head->if_none_match, head->last_event_id,
    head->is_websocket,  conn->body != NULL ? conn->body : "",
    conn->body_length};
  return request;
}

static void upgrade(sc_conn* conn) {
  if(hold_output_or_wait_for_memory(conn) == false) {
    refuse(conn, 503, "no memory for a data socket now: try again");
    return;
  }
  int32_t length = conn->config->websocket_reply(
    conn->incoming_or_null->request.websocket_key,
    conn->out_or_null_when_all_is_sent, conn->sizes.out_bytes);
  if(length < 0) {
    refuse(conn, 400, "a bad Sec-WebSocket-Key");
    return;
  }
  conn->socket = sc_api_socket_open(conn->config->api);
  uint32_t alive_ms = sc_api_alive_ms(conn->config->api);
  if(conn->socket == NULL) {
    refuse(conn, 503, "too many data sockets without a hello");
    return;
  }
  conn->out_at = 0;
  conn->out_n = (size_t)length;
  set_unacknowledged_data_timeout(conn, alive_ms);
  conn->state = SC_CONN_SOCKET;
}

static sc_conn_request request_of(const sc_conn* conn) {
  bool is_in_memory = conn->body != NULL;
  sc_conn_request request = {
    &conn->incoming_or_null->request, is_in_memory ? conn->body : "",
    is_in_memory ? conn->body_length : 0, conn->is_plain_http_on_https_port,
    conn->io.local_ipv4_network_order(conn->io.context)};
  return request;
}

static void keep_alive_if_asked(sc_conn* conn) {
  conn->reply.head.is_keep_alive =
    conn->incoming_or_null->request.is_keep_alive &&
    !conn->is_plain_http_on_https_port;
}

static void finish_the_written_body(sc_conn* conn) {
  keep_alive_if_asked(conn);
  sc_conn_request request = request_of(conn);
  conn->is_writing_the_body = false;
  conn->body_writer.finish(conn->body_writer.context, &request, &conn->reply);
  conn->state = SC_CONN_REPLY;
}

static void dispatch(sc_conn* conn) {
  keep_alive_if_asked(conn);
  sc_conn_request request = request_of(conn);
  switch(
    conn->config->route(conn->config->route_context, &request, &conn->reply)) {
    case SC_API_REPLIED:
      conn->state = SC_CONN_REPLY;
      break;
    case SC_API_EVENTS:
      conn->state = SC_CONN_EVENTS_OPEN;
      conn->has_asked_events = false;
      break;
    case SC_API_DATA:
      upgrade(conn);
      break;
  }
}

static void take_the_whole_body(sc_conn* conn) {
  if(conn->is_writing_the_body) {
    finish_the_written_body(conn);
    return;
  }
  if(conn->body != NULL) conn->body[conn->body_want] = 0;
  dispatch(conn);
}

static void choose_where_the_body_goes(sc_conn* conn) {
  sc_conn_request request = request_of(conn);
  size_t content_length = request.head->content_length;
  sc_conn_body_destination destination =
    conn->config->choose_the_body_destination(conn->config->body_context,
                                              &request, &conn->reply);
  switch(destination.place) {
    case SC_CONN_BODY_REFUSED:
      refuse_with_the_chosen_reply(conn);
      return;
    case SC_CONN_BODY_IN_MEMORY:
      conn->body = destination.memory_of_the_length_and_a_nul_or_null;
      if(conn->body == NULL && content_length > 0) {
        refuse_before_the_body(conn, 503, NO_ROOM_FOR_THE_BODY_MESSAGE);
        return;
      }
      break;
    case SC_CONN_BODY_TO_A_WRITER:
      conn->body_writer = destination.writer;
      conn->is_writing_the_body = true;
      break;
  }
  conn->body_want = content_length;
  conn->body_length = 0;
  if(conn->body_want == 0) {
    take_the_whole_body(conn);
    return;
  }
  conn->state = SC_CONN_BODY;
}

static void feed_head(sc_conn* conn) {
  sc_conn_request_in_progress* incoming = conn->incoming_or_null;
  size_t used = 0;
  sc_http_feed_result result =
    sc_http_feed(&incoming->parser, incoming->in + incoming->in_at,
                 incoming->in_n - incoming->in_at, &used, &incoming->request);
  incoming->in_at += used;
  if(result == SC_HTTP_MORE) return;
  if(result != SC_HTTP_HEAD) {
    sc_http_refusal refusal = sc_http_refusal_of(result);
    refuse_before_the_body(conn, refusal.code, refusal.message);
    return;
  }
  choose_where_the_body_goes(conn);
}

static void feed_body(sc_conn* conn) {
  sc_conn_request_in_progress* incoming = conn->incoming_or_null;
  size_t have = incoming->in_n - incoming->in_at;
  size_t left = conn->body_want - conn->body_length;
  size_t taken = have < left ? have : left;
  const char* arrived = incoming->in + incoming->in_at;
  if(conn->is_writing_the_body) {
    conn->body_writer.add(conn->body_writer.context, arrived, taken);
  } else {
    memcpy(conn->body + conn->body_length, arrived, taken);
  }
  incoming->in_at += taken;
  conn->body_length += taken;
  if(conn->body_length < conn->body_want) return;
  take_the_whole_body(conn);
}

static bool has_input_or_ended(const sc_conn* conn) {
  if(conn->io.has_input_or_ended_or_null == NULL) return true;
  return conn->io.has_input_or_ended_or_null(conn->io.context);
}

static bool is_between_requests(const sc_conn* conn) {
  if(conn->state != SC_CONN_HEAD) return false;
  return conn->incoming_or_null == NULL ||
         (conn->incoming_or_null->parser.length == 0 &&
          is_input_left(conn) == false);
}

static bool read_input_or_stop(sc_conn* conn, uint32_t now) {
  if(conn->incoming_or_null == NULL && has_input_or_ended(conn) == false)
    return false;
  if(hold_a_request_or_wait_for_memory(conn) == false) return false;
  sc_conn_request_in_progress* incoming = conn->incoming_or_null;
  int32_t got =
    conn->io.read(conn->io.context, incoming->in, conn->sizes.in_bytes);
  if(got == SC_CONN_AGAIN) return false;
  if(got <= 0) {
    sc_conn_close(conn);
    return false;
  }
  incoming->in_at = 0;
  incoming->in_n = (size_t)got;
  conn->last_active_ms = now;
  return true;
}

static void take_request_bytes(sc_conn* conn, uint32_t now) {
  while(conn->state == SC_CONN_HEAD || conn->state == SC_CONN_BODY) {
    if(is_input_left(conn) == false && read_input_or_stop(conn, now) == false)
      return;
    if(conn->state == SC_CONN_HEAD) {
      feed_head(conn);
    } else {
      feed_body(conn);
    }
  }
}

static bool is_the_request_still_needed(const sc_conn* conn) {
  return conn->state == SC_CONN_BODY ||
         conn->state == SC_CONN_EVENTS_OPEN ||
         (conn->state == SC_CONN_HEAD && is_between_requests(conn) == false);
}

static void take_request(sc_conn* conn, uint32_t now) {
  take_request_bytes(conn, now);
  if(is_the_request_still_needed(conn) == false)
    forget_the_request_unless_the_next_one_follows_it(conn);
}

static void begin_the_drain_after_a_refusal(sc_conn* conn, uint32_t now) {
  forget_the_request(conn);
  conn->drained_bytes = 0;
  conn->state_since_ms = now;
  conn->state = SC_CONN_DRAIN_AFTER_A_REFUSAL;
}

static bool is_the_drain_over(const sc_conn* conn, uint32_t now) {
  return now - conn->state_since_ms >= SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_MS ||
         conn->drained_bytes >= SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_BYTES;
}

static void drain_after_a_refusal(sc_conn* conn, uint32_t now) {
  char dropped[DRAIN_READ_BYTES];
  while(conn->state == SC_CONN_DRAIN_AFTER_A_REFUSAL) {
    if(is_the_drain_over(conn, now)) {
      sc_conn_close(conn);
      return;
    }
    int32_t got = conn->io.read(conn->io.context, dropped, sizeof dropped);
    if(got == SC_CONN_AGAIN) return;
    if(got <= 0) {
      sc_conn_close(conn);
      return;
    }
    conn->drained_bytes += (size_t)got;
    conn->last_active_ms = now;
  }
}

static void finish_request(sc_conn* conn, uint32_t now) {
  give_body(conn);
  if(conn->is_refused_before_the_body) {
    begin_the_drain_after_a_refusal(conn, now);
    drain_after_a_refusal(conn, now);
    return;
  }
  if(conn->reply.head.is_keep_alive == false) {
    sc_conn_close(conn);
    return;
  }
  begin_head(conn, now);
  take_request(conn, now);
}

static void take_stream(sc_conn* conn, uint32_t now) {
  char bytes[SC_WS_UP_BUFFER];
  while(sc_conn_is_stream(conn)) {
    int32_t got = conn->io.read(conn->io.context, bytes, sizeof bytes);
    if(got == SC_CONN_AGAIN) return;
    if(got <= 0) {
      sc_conn_close(conn);
      return;
    }
    conn->last_active_ms = now;
    if(conn->state == SC_CONN_SOCKET) {
      sc_api_socket_received(conn->socket, (const uint8_t*)bytes, (size_t)got);
    }
  }
}

void sc_conn_begin(sc_conn* conn, const sc_conn_config* config,
                   const sc_conn_io* io, const sc_conn_sizes* sizes,
                   bool is_plain_on_tls, uint32_t now) {
  conn->config = config;
  conn->io = *io;
  conn->is_plain_http_on_https_port = is_plain_on_tls;
  conn->sizes = *sizes;
  conn->incoming_or_null = NULL;
  conn->out_or_null_when_all_is_sent = NULL;
  conn->body = NULL;
  conn->body_length = 0;
  conn->body_want = 0;
  conn->is_writing_the_body = false;
  memset(&conn->body_writer, 0, sizeof conn->body_writer);
  memset(&conn->reply, 0, sizeof conn->reply);
  conn->socket = NULL;
  conn->out_at = 0;
  conn->out_n = 0;
  conn->drained_bytes = 0;
  begin_head(conn, now);
}

void sc_conn_input(sc_conn* conn, uint32_t now) {
  switch(conn->state) {
    case SC_CONN_HEAD:
    case SC_CONN_BODY:
      take_request(conn, now);
      break;
    case SC_CONN_EVENTS_OPEN:
    case SC_CONN_EVENTS:
    case SC_CONN_SOCKET:
      take_stream(conn, now);
      break;
    case SC_CONN_DRAIN_AFTER_A_REFUSAL:
      drain_after_a_refusal(conn, now);
      break;
    case SC_CONN_REPLY:
    case SC_CONN_CLOSED:
      break;
  }
}

static bool open_events(sc_conn* conn, uint32_t now) {
  sc_api_request request = api_request(conn);
  if(conn->has_asked_events == false) {
    conn->has_asked_events = true;
    conn->state_since_ms = now;
  }
  bool is_filled = sc_api_open_events(conn->config->api, &request,
                                      now - conn->state_since_ms, &conn->reply);
  uint32_t alive_ms = sc_api_alive_ms(conn->config->api);
  if(is_filled == false) return false;
  if(conn->reply.body == SC_API_BODY_STREAM) {
    set_unacknowledged_data_timeout(conn,
                                    alive_ms / SC_API_HEARTBEATS_PER_ALIVE);
    conn->state = SC_CONN_EVENTS;
  } else {
    conn->state = SC_CONN_REPLY;
  }
  forget_the_request_unless_the_next_one_follows_it(conn);
  return true;
}

static void send_until_nothing_is_left_or_the_peer_is_full(sc_conn* conn,
                                                           uint32_t now) {
  for(;;) {
    if(conn->state == SC_CONN_CLOSED) return;
    if(flush_pending_bytes(conn, now) == false) {
      sc_conn_close(conn);
      return;
    }
    if(conn->out_n > 0) return;
    int32_t n = 0;
    switch(conn->state) {
      case SC_CONN_REPLY:
        if(hold_output_or_wait_for_memory(conn) == false) return;
        n = sc_api_reply_pull(&conn->reply, conn->out_or_null_when_all_is_sent,
                              conn->sizes.out_bytes);
        if(n == SC_API_PULL_DONE) {
          finish_request(conn, now);
          if(conn->state == SC_CONN_REPLY ||
             conn->state == SC_CONN_EVENTS_OPEN ||
             conn->state == SC_CONN_SOCKET) {
            continue;
          }
          return;
        }
        if(n <= 0) {
          sc_conn_close(conn);
          return;
        }
        break;
      case SC_CONN_EVENTS_OPEN:
        if(open_events(conn, now) == false) return;
        continue;
      case SC_CONN_EVENTS:
        if(hold_output_or_wait_for_memory(conn) == false) return;
        n = sc_api_reply_pull(&conn->reply, conn->out_or_null_when_all_is_sent,
                              conn->sizes.out_bytes);
        if(n == SC_API_PULL_NOTHING) return;
        if(n < 0) {
          sc_conn_close(conn);
          return;
        }
        break;
      case SC_CONN_SOCKET:
        if(hold_output_or_wait_for_memory(conn) == false) return;
        n = sc_api_socket_pull(conn->socket,
                               (uint8_t*)conn->out_or_null_when_all_is_sent,
                               conn->sizes.out_bytes);
        if(n == 0) return;
        if(n < 0) {
          sc_conn_close(conn);
          return;
        }
        break;
      case SC_CONN_HEAD:
      case SC_CONN_BODY:
      case SC_CONN_DRAIN_AFTER_A_REFUSAL:
      case SC_CONN_CLOSED:
        return;
    }
    conn->out_at = 0;
    conn->out_n = (size_t)n;
  }
}

void sc_conn_output(sc_conn* conn, uint32_t now) {
  send_until_nothing_is_left_or_the_peer_is_full(conn, now);
  if(conn->out_n == 0) forget_the_output(conn);
}

static bool is_the_exchange_over_its_limit(const sc_conn* conn, uint32_t now) {
  uint32_t limit_ms = conn->config->exchange_max_ms_or_0;
  return limit_ms != 0 && now - conn->state_since_ms >= limit_ms;
}

void sc_conn_close_if_stalled(sc_conn* conn, uint32_t now) {
  switch(conn->state) {
    case SC_CONN_HEAD:
    case SC_CONN_BODY:
    case SC_CONN_REPLY:
      if(now - conn->last_active_ms >= conn->config->idle_close_ms ||
         is_the_exchange_over_its_limit(conn, now))
        sc_conn_close(conn);
      break;
    case SC_CONN_EVENTS_OPEN:
    case SC_CONN_EVENTS:
    case SC_CONN_SOCKET:
    case SC_CONN_DRAIN_AFTER_A_REFUSAL:
    case SC_CONN_CLOSED:
      break;
  }
}

bool sc_conn_is_taking_input(const sc_conn* conn) {
  switch(conn->state) {
    case SC_CONN_HEAD:
    case SC_CONN_BODY:
    case SC_CONN_EVENTS_OPEN:
    case SC_CONN_EVENTS:
    case SC_CONN_SOCKET:
    case SC_CONN_DRAIN_AFTER_A_REFUSAL:
      return true;
    case SC_CONN_REPLY:
    case SC_CONN_CLOSED:
      return false;
  }
  return false;
}

bool sc_conn_is_stream(const sc_conn* conn) {
  return conn->state == SC_CONN_EVENTS_OPEN ||
         conn->state == SC_CONN_EVENTS ||
         conn->state == SC_CONN_SOCKET;
}

bool sc_conn_is_idle(const sc_conn* conn) { return is_between_requests(conn); }

bool sc_conn_has_output(const sc_conn* conn) { return conn->out_n > 0; }
