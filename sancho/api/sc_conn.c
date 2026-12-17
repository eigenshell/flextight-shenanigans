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

void sc_conn_close(sc_conn* conn) {
  if(conn->state == SC_CONN_CLOSED) return;
  sc_api_reply_end(&conn->reply);
  if(conn->socket != NULL) sc_api_socket_end(conn->socket);
  conn->socket = NULL;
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

static void dispatch(sc_conn* conn) {
  conn->reply.head.is_keep_alive =
    conn->request.is_keep_alive && !conn->is_plain_http_on_https_port;
  sc_conn_request request = {
    &conn->request, conn->body != NULL ? conn->body : "", conn->body_length,
    conn->is_plain_http_on_https_port,
    conn->io.local_ipv4_network_order(conn->io.context)};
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

static const char* body_refusal_message(const sc_conn_config* config) {
  if(config->body_refusal_message_or_null == NULL)
    return SC_HTTP_BAD_REQUEST_MESSAGE;
  return config->body_refusal_message_or_null;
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
  int code = conn->config->body_refusal_status_or_0(
    conn->request.decoded_path, conn->request.content_length);
  if(code != 0) {
    refuse_before_the_body(conn, code, body_refusal_message(conn->config));
    return;
  }
  conn->body_want = conn->request.content_length;
  conn->body_length = 0;
  if(conn->body_want == 0) {
    dispatch(conn);
    return;
  }
  conn->body = conn->config->take_body_memory_or_null(
    conn->config->body_context, conn->body_want);
  if(conn->body == NULL) {
    conn->body_want = 0;
    refuse_before_the_body(conn, 503, "no room for the body now: try again");
    return;
  }
  conn->body[0] = 0;
  conn->state = SC_CONN_BODY;
}

static void feed_body(sc_conn* conn) {
  size_t have = conn->in_n - conn->in_at;
  size_t left = conn->body_want - conn->body_length;
  size_t taken = have < left ? have : left;
  memcpy(conn->body + conn->body_length, conn->in + conn->in_at, taken);
  conn->in_at += taken;
  conn->body_length += taken;
  if(conn->body_length < conn->body_want) return;
  conn->body[conn->body_want] = 0;
  dispatch(conn);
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
