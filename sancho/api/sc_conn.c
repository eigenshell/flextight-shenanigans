/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_conn.h */
#include "sc_conn.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_http.h"
#include "sc_ws.h"

/* a pull's buffer must take a pull's least */
typedef char out_fits_a_pull[SC_CONN_OUT_BYTES >= SC_API_PULL_MIN ? 1 : -1];

static void enter(const sc_conn* conn) {
  if(conn->config->enter != NULL) conn->config->enter();
}

static void leave(const sc_conn* conn) {
  if(conn->config->leave != NULL) conn->config->leave();
}

static void give_body(sc_conn* conn) {
  if(conn->body != NULL)
    conn->config->body_give(conn->config->body_context, conn->body);
  conn->body = NULL;
  conn->body_length = 0;
  conn->body_want = 0;
}

void sc_conn_close(sc_conn* conn) {
  if(conn->state == SC_CONN_CLOSED) return;
  enter(conn);
  sc_api_reply_end(&conn->reply);
  if(conn->socket != NULL) sc_api_socket_end(conn->socket);
  leave(conn);
  conn->socket = NULL;
  give_body(conn);
  conn->state = SC_CONN_CLOSED;
}

/* the pending bytes out as far as they go; false: the connection broke */
static bool flush(sc_conn* conn, uint32_t now) {
  while(conn->out_at < conn->out_n) {
    int32_t sent = conn->io.write(conn->io.context, conn->out + conn->out_at,
                                  conn->out_n - conn->out_at);
    if(sent == SC_CONN_AGAIN) return true;
    if(sent <= 0) return false;
    /* safe: sent > 0 */
    conn->out_at += (size_t)sent;
    conn->active_ms = now;
  }
  conn->out_at = 0;
  conn->out_n = 0;
  return true;
}

static void set_timeout(sc_conn* conn, uint32_t ms) {
  if(conn->io.set_timeout != NULL) conn->io.set_timeout(conn->io.context, ms);
}

/* --- a request */

/* a refusal (the head, the body or the upgrade), the connection closed
 * after it */
static void refuse(sc_conn* conn, int code, const char* message) {
  conn->reply.head.is_keep_alive = false;
  sc_api_reply_error(&conn->reply, code, message);
  conn->state = SC_CONN_REPLY;
}

static void begin_head(sc_conn* conn, uint32_t now) {
  conn->state = SC_CONN_HEAD;
  sc_http_reset(&conn->parser);
  memset(&conn->request, 0, sizeof conn->request);
  conn->since_ms = now;
  conn->active_ms = now;
}

/* the request's view for the API's stream calls */
static sc_api_request api_request(const sc_conn* conn) {
  const sc_http_request* head = &conn->request;
  sc_api_request request = {
    head->method,        head->path,
    head->query,         head->token,
    head->if_none_match, head->last_event_id,
    head->is_websocket,  conn->body != NULL ? conn->body : "",
    conn->body_length};
  return request;
}

/* GET /api/data's Upgrade: its 101, then the data socket */
static void upgrade(sc_conn* conn) {
  int32_t length = conn->config->websocket_reply(conn->request.websocket_key,
                                                 conn->out, sizeof conn->out);
  if(length < 0) {
    refuse(conn, 400, "a bad Sec-WebSocket-Key");
    return;
  }
  enter(conn);
  conn->socket = sc_api_socket_open(conn->config->api);
  uint32_t alive_ms = sc_api_alive_ms(conn->config->api);
  leave(conn);
  if(conn->socket == NULL) {
    refuse(conn, 503, "too many data sockets without a hello");
    return;
  }
  conn->out_at = 0;
  /* safe: length >= 0 */
  conn->out_n = (size_t)length;
  set_timeout(conn, alive_ms);
  conn->state = SC_CONN_SOCKET;
}

static void dispatch(sc_conn* conn) {
  conn->reply.head.is_keep_alive =
    conn->request.is_keep_alive && !conn->is_plain_on_tls;
  sc_conn_request request = {&conn->request,
                             conn->body != NULL ? conn->body : "",
                             conn->body_length, conn->is_plain_on_tls};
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

static void feed_head(sc_conn* conn) {
  size_t used = 0;
  sc_http_feed_result result =
    sc_http_feed(&conn->parser, conn->in + conn->in_at,
                 conn->in_n - conn->in_at, &used, &conn->request);
  conn->in_at += used;
  if(result == SC_HTTP_MORE) return;
  if(result != SC_HTTP_HEAD) {
    refuse(conn, (int)result, "bad request");
    return;
  }
  int code = conn->config->check_length(conn->request.path,
                                        conn->request.content_length);
  if(code != 0) {
    refuse(conn, code, "bad request");
    return;
  }
  conn->body_want = conn->request.content_length;
  conn->body_length = 0;
  if(conn->body_want == 0) {
    dispatch(conn);
    return;
  }
  conn->body =
    conn->config->body_take(conn->config->body_context, conn->body_want);
  if(conn->body == NULL) {
    conn->body_want = 0;
    refuse(conn, 503, "no room for the body now: try again");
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

/* the head's and the body's bytes, as far as they have come */
static void take_request(sc_conn* conn, uint32_t now) {
  while(conn->state == SC_CONN_HEAD || conn->state == SC_CONN_BODY) {
    if(conn->in_at == conn->in_n) {
      int32_t got = conn->io.read(conn->io.context, conn->in, sizeof conn->in);
      if(got == SC_CONN_AGAIN) return;
      /* the peer's close (between requests: the connection's end), or
       * it broke */
      if(got <= 0) {
        sc_conn_close(conn);
        return;
      }
      conn->in_at = 0;
      /* safe: got > 0 */
      conn->in_n = (size_t)got;
      conn->active_ms = now;
    }
    if(conn->state == SC_CONN_HEAD) {
      feed_head(conn);
    } else {
      feed_body(conn);
    }
  }
}

/* a reply whole: the next request (kept), or the close */
static void finish_request(sc_conn* conn, uint32_t now) {
  give_body(conn);
  if(conn->reply.head.is_keep_alive == false) {
    sc_conn_close(conn);
    return;
  }
  begin_head(conn, now);
  /* the next request may have come in the same read */
  take_request(conn, now);
}

/* --- a stream's and a socket's bytes in */

static void take_stream(sc_conn* conn, uint32_t now) {
  char bytes[SC_WS_UP_BUFFER];
  while(sc_conn_is_stream(conn)) {
    int32_t got = conn->io.read(conn->io.context, bytes, sizeof bytes);
    if(got == SC_CONN_AGAIN) return;
    /* the page closed (a reload), or the connection broke */
    if(got <= 0) {
      sc_conn_close(conn);
      return;
    }
    conn->active_ms = now;
    /* safe: got > 0; an event stream's page sends nothing: dropped */
    if(conn->state == SC_CONN_SOCKET) {
      enter(conn);
      sc_api_socket_received(conn->socket, (const uint8_t*)bytes, (size_t)got);
      leave(conn);
    }
  }
}

void sc_conn_begin(sc_conn* conn, const sc_conn_config* config,
                   const sc_conn_io* io, bool is_plain_on_tls, uint32_t now) {
  conn->config = config;
  conn->io = *io;
  conn->is_plain_on_tls = is_plain_on_tls;
  conn->in_at = 0;
  conn->in_n = 0;
  conn->body = NULL;
  conn->body_length = 0;
  conn->body_want = 0;
  memset(&conn->reply, 0, sizeof conn->reply);
  conn->socket = NULL;
  conn->out_at = 0;
  conn->out_n = 0;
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
    case SC_CONN_REPLY:
    case SC_CONN_CLOSED:
      break;
  }
}

/* --- a connection's bytes out */

/* the event stream's slot asked for: false, not yet */
static bool open_events(sc_conn* conn, uint32_t now) {
  sc_api_request request = api_request(conn);
  /* the wait counts from the first ask, whenever the transport first
   * steps the output after the dispatch: a first ask (0 ms) is what lets
   * a controller's stream take over its older one */
  if(conn->has_asked_events == false) {
    conn->has_asked_events = true;
    conn->since_ms = now;
  }
  enter(conn);
  bool is_filled = sc_api_open_events(conn->config->api, &request,
                                      now - conn->since_ms, &conn->reply);
  uint32_t alive_ms = sc_api_alive_ms(conn->config->api);
  leave(conn);
  if(is_filled == false) return false;
  if(conn->reply.body == SC_API_BODY_STREAM) {
    set_timeout(conn, alive_ms / SC_API_HEARTBEATS_PER_ALIVE);
    conn->state = SC_CONN_EVENTS;
  } else {
    /* refused (503): the reply, then the close */
    conn->state = SC_CONN_REPLY;
  }
  return true;
}

void sc_conn_output(sc_conn* conn, uint32_t now) {
  for(;;) {
    if(conn->state == SC_CONN_CLOSED) return;
    if(flush(conn, now) == false) {
      sc_conn_close(conn);
      return;
    }
    /* still pending: the transport's room first */
    if(conn->out_n > 0) return;
    int32_t n = 0;
    switch(conn->state) {
      case SC_CONN_REPLY:
        n = sc_api_reply_pull(&conn->reply, conn->out, sizeof conn->out);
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
        enter(conn);
        n = sc_api_reply_pull(&conn->reply, conn->out, sizeof conn->out);
        leave(conn);
        if(n == SC_API_PULL_NOTHING) return;
        if(n < 0) {
          sc_conn_close(conn);
          return;
        }
        break;
      case SC_CONN_SOCKET:
        enter(conn);
        n = sc_api_socket_pull(conn->socket, (uint8_t*)conn->out,
                               sizeof conn->out);
        leave(conn);
        if(n == 0) return;
        if(n < 0) {
          sc_conn_close(conn);
          return;
        }
        break;
      case SC_CONN_HEAD:
      case SC_CONN_BODY:
      case SC_CONN_CLOSED:
        return;
    }
    conn->out_at = 0;
    /* safe: n > 0 */
    conn->out_n = (size_t)n;
  }
}

void sc_conn_look_at_time(sc_conn* conn, uint32_t now) {
  switch(conn->state) {
    case SC_CONN_HEAD:
    case SC_CONN_BODY:
    case SC_CONN_REPLY:
      if(now - conn->active_ms >= conn->config->idle_ms) sc_conn_close(conn);
      break;
    /* the streams' own timers (the heartbeat, the ping, a dead peer's
     * timeout) end them */
    case SC_CONN_EVENTS_OPEN:
    case SC_CONN_EVENTS:
    case SC_CONN_SOCKET:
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
