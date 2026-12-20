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

static void give_body(sc_conn* conn) {
  if(conn->body != NULL)
    conn->config->give_body_memory(conn->config->body_context, conn->body);
  conn->body = NULL;
  conn->body_length = 0;
  conn->body_want = 0;
}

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
  conn->state = SC_CONN_CLOSED;
}

static bool flush_pending_bytes(sc_conn* conn, uint32_t now) {
  while(conn->out_at < conn->out_n) {
    int32_t sent = conn->io.write(conn->io.context, conn->out + conn->out_at,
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
  sc_http_reset(&conn->parser);
  memset(&conn->request, 0, sizeof conn->request);
  conn->is_refused_before_the_body = false;
  conn->state_since_ms = now;
  conn->last_active_ms = now;
}

static sc_api_request api_request(const sc_conn* conn) {
  const sc_http_request* head = &conn->request;
  sc_api_request request = {
    head->method,        head->decoded_path,
    head->raw_query,     head->token,
    head->if_none_match, head->last_event_id,
    head->is_websocket,  conn->body != NULL ? conn->body : "",
    conn->body_length};
  return request;
}

static void upgrade(sc_conn* conn) {
  int32_t length = conn->config->websocket_reply(conn->request.websocket_key,
                                                 conn->out, conn->out_bytes);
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
    &conn->request, is_in_memory ? conn->body : "",
    is_in_memory ? conn->body_length : 0, conn->is_plain_http_on_https_port,
    conn->io.local_ipv4_network_order(conn->io.context)};
  return request;
}

static void keep_alive_if_asked(sc_conn* conn) {
  conn->reply.head.is_keep_alive =
    conn->request.is_keep_alive && !conn->is_plain_http_on_https_port;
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
  sc_conn_body_destination destination =
    conn->config->choose_the_body_destination(conn->config->body_context,
                                              &request, &conn->reply);
  switch(destination.place) {
    case SC_CONN_BODY_REFUSED:
      refuse_with_the_chosen_reply(conn);
      return;
    case SC_CONN_BODY_IN_MEMORY:
      conn->body = destination.memory_of_the_length_and_a_nul_or_null;
      if(conn->body == NULL && conn->request.content_length > 0) {
        refuse_before_the_body(conn, 503, NO_ROOM_FOR_THE_BODY_MESSAGE);
        return;
      }
      break;
    case SC_CONN_BODY_TO_A_WRITER:
      conn->body_writer = destination.writer;
      conn->is_writing_the_body = true;
      break;
  }
  conn->body_want = conn->request.content_length;
  conn->body_length = 0;
  if(conn->body_want == 0) {
    take_the_whole_body(conn);
    return;
  }
  conn->state = SC_CONN_BODY;
}

static void feed_head(sc_conn* conn) {
  size_t used = 0;
  sc_http_feed_result result =
    sc_http_feed(&conn->parser, conn->in + conn->in_at,
                 conn->in_n - conn->in_at, &used, &conn->request);
  conn->in_at += used;
  if(result == SC_HTTP_MORE) return;
  if(result != SC_HTTP_HEAD) {
    sc_http_refusal refusal = sc_http_refusal_of(result);
    refuse_before_the_body(conn, refusal.code, refusal.message);
    return;
  }
  choose_where_the_body_goes(conn);
}

static void feed_body(sc_conn* conn) {
  size_t have = conn->in_n - conn->in_at;
  size_t left = conn->body_want - conn->body_length;
  size_t taken = have < left ? have : left;
  const char* arrived = conn->in + conn->in_at;
  if(conn->is_writing_the_body) {
    conn->body_writer.add(conn->body_writer.context, arrived, taken);
  } else {
    memcpy(conn->body + conn->body_length, arrived, taken);
  }
  conn->in_at += taken;
  conn->body_length += taken;
  if(conn->body_length < conn->body_want) return;
  take_the_whole_body(conn);
}

static void take_request(sc_conn* conn, uint32_t now) {
  while(conn->state == SC_CONN_HEAD || conn->state == SC_CONN_BODY) {
    if(conn->in_at == conn->in_n) {
      int32_t got = conn->io.read(conn->io.context, conn->in, conn->in_bytes);
      if(got == SC_CONN_AGAIN) return;
      if(got <= 0) {
        sc_conn_close(conn);
        return;
      }
      conn->in_at = 0;
      conn->in_n = (size_t)got;
      conn->last_active_ms = now;
    }
    if(conn->state == SC_CONN_HEAD) {
      feed_head(conn);
    } else {
      feed_body(conn);
    }
  }
}

static void begin_the_drain_after_a_refusal(sc_conn* conn, uint32_t now) {
  conn->in_at = conn->in_n;
  conn->drained_bytes = 0;
  conn->state_since_ms = now;
  conn->state = SC_CONN_DRAIN_AFTER_A_REFUSAL;
}

static bool is_the_drain_over(const sc_conn* conn, uint32_t now) {
  return now - conn->state_since_ms >= SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_MS ||
         conn->drained_bytes >= SC_CONN_DRAIN_AFTER_A_REFUSAL_MAX_BYTES;
}

static void drain_after_a_refusal(sc_conn* conn, uint32_t now) {
  while(conn->state == SC_CONN_DRAIN_AFTER_A_REFUSAL) {
    if(is_the_drain_over(conn, now)) {
      sc_conn_close(conn);
      return;
    }
    int32_t got = conn->io.read(conn->io.context, conn->in, conn->in_bytes);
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
                   const sc_conn_io* io, const sc_conn_buffers* buffers,
                   bool is_plain_on_tls, uint32_t now) {
  conn->config = config;
  conn->io = *io;
  conn->is_plain_http_on_https_port = is_plain_on_tls;
  conn->in = buffers->in;
  conn->in_bytes = buffers->in_bytes;
  conn->out = buffers->out;
  conn->out_bytes = buffers->out_bytes;
  conn->in_at = 0;
  conn->in_n = 0;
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
  return true;
}

void sc_conn_output(sc_conn* conn, uint32_t now) {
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
        n = sc_api_reply_pull(&conn->reply, conn->out, conn->out_bytes);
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
        n = sc_api_reply_pull(&conn->reply, conn->out, conn->out_bytes);
        if(n == SC_API_PULL_NOTHING) return;
        if(n < 0) {
          sc_conn_close(conn);
          return;
        }
        break;
      case SC_CONN_SOCKET:
        n = sc_api_socket_pull(conn->socket, (uint8_t*)conn->out,
                               conn->out_bytes);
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

bool sc_conn_is_idle(const sc_conn* conn) {
  return conn->state == SC_CONN_HEAD &&
         conn->parser.length == 0 &&
         conn->in_at == conn->in_n;
}

bool sc_conn_has_output(const sc_conn* conn) { return conn->out_n > 0; }
