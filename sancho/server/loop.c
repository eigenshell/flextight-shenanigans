/* SPDX-License-Identifier: GPL-2.0-or-later */
/* loop.h. Each turn: poll every connection (and the listen socket, and
 * the wake pipe) at once; read what a state takes; pull a connection's
 * next bytes when its last ones went (the pull is the flow control: a
 * slow page holds its own connection, no one else's); its timers; the
 * tick. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* accept4 */
#endif
#include "loop.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "control.h"
#include "http.h"
#include "sc_api.h"
#include "sc_http.h"
#include "sc_ws.h"
#include "tls.h"

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS (MSG_NOSIGNAL | MSG_DONTWAIT)
#else
#define SEND_FLAGS MSG_DONTWAIT
#endif

/* a read or a write that would wait */
#define AGAIN (-2)
/* the loop turns at least this often while a stream or a data socket is
 * open, or a stream asks for its slot (their timers: the heartbeat, the
 * ping, the hello, the linger, the slot's retries) */
#define STREAM_LOOK_MS 50
/* else at least this often (the idle connections, the watchdog) */
#define IDLE_LOOK_MS 1000
/* bytes read at a time, kept for the head or the body (or the next
 * request: a kept connection's) */
#define IN_BYTES 2048
/* a pull's buffer: a reply goes out in writes of up to this */
#define OUT_BYTES 16384

typedef enum {
  /* the https port: the first byte decides (TLS, or plain http) */
  STATE_FIRST,
  STATE_HANDSHAKE,
  /* a request's head, its body */
  STATE_HEAD,
  STATE_BODY,
  /* a reply pulled and sent; then the next request, or the close */
  STATE_REPLY,
  /* an event stream asking for its slot, the stream */
  STATE_EVENTS_OPEN,
  STATE_EVENTS,
  /* the data socket (its 101 first) */
  STATE_SOCKET,
  /* the last reply goes out, then the close */
  STATE_CLOSING,
  /* closed: freed at the turn's end */
  STATE_CLOSED
} conn_state;

typedef struct conn {
  int fd;
  conn_state state;
  /* the TLS session (NULL: plain) */
  tls_session* tls;
  /* TLS needs the socket's room before it reads on (or handshakes) */
  bool wants_write;
  /* plain http on the https port: one redirect, then the close */
  bool is_plain_on_tls;
  /* the state began; the last bytes read or written */
  uint32_t since_ms;
  uint32_t active_ms;
  /* read, not yet the head's or the body's */
  char in[IN_BYTES];
  size_t in_at, in_n;
  sc_http_parser parser;
  sc_http_request request;
  http_req req;
  size_t body_want;
  sc_api_reply reply;
  sc_api_socket* socket;
  /* being sent */
  char out[OUT_BYTES];
  size_t out_at, out_n;
} conn;

static int g_wake[2] = {-1, -1};
static conn* g_conns[LOOP_CONNECTIONS_MAX];
static const loop_config* g_config;

int loop_init(void) {
  if(pipe(g_wake) != 0) return -1;
  for(int end = 0; end < 2; end++) {
    int flags = fcntl(g_wake[end], F_GETFL);
    if(flags < 0 || fcntl(g_wake[end], F_SETFL, flags | O_NONBLOCK) != 0)
      return -1;
    fcntl(g_wake[end], F_SETFD, FD_CLOEXEC);
  }
  return 0;
}

void loop_wake(void) {
  char byte = 1;
  /* a full pipe: the loop is woken already */
  ssize_t written = write(g_wake[1], &byte, 1);
  (void)written;
}

void loop_wake_hook(void* context) {
  (void)context;
  loop_wake();
}

static void drain_wake(void) {
  char bytes[64];
  while(read(g_wake[0], bytes, sizeof bytes) > 0) {
  }
}

/* data unacknowledged this long breaks the connection: a dead page's
 * stream or socket ends (its bytes wait in our buffer meanwhile) */
static void set_user_timeout(int fd, uint32_t ms) {
#ifdef TCP_USER_TIMEOUT
  unsigned int value = ms;
  setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &value, sizeof value);
#else
  (void)fd;
  (void)ms;
#endif
}

/* --- a connection's bytes */

static int conn_read(conn* c, char* b, size_t n) {
  if(c->tls != NULL) {
    bool wants_write = false;
    int got = tls_read(c->tls, b, n, &wants_write);
    c->wants_write = got == TLS_AGAIN && wants_write;
    return got == TLS_AGAIN ? AGAIN : got;
  }
  ssize_t got;
  do {
    got = recv(c->fd, b, n, MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got >= 0) return (int)got;
  return errno == EAGAIN || errno == EWOULDBLOCK ? AGAIN : -1;
}

static int conn_write(conn* c, const char* b, size_t n) {
  if(c->tls != NULL) {
    bool wants_write = false;
    int sent = tls_write(c->tls, b, n, &wants_write);
    return sent == TLS_AGAIN ? AGAIN : sent;
  }
  ssize_t sent;
  do {
    sent = send(c->fd, b, n, SEND_FLAGS);
  } while(sent < 0 && errno == EINTR);
  if(sent >= 0) return (int)sent;
  return errno == EAGAIN || errno == EWOULDBLOCK ? AGAIN : -1;
}

/* Closed now: the reply's state ended (an event stream's slot), the
 * data socket's, the TLS session, the socket; freed at the turn's end. */
static void conn_close(conn* c) {
  if(c->state == STATE_CLOSED) return;
  control_end_reply(&c->reply);
  if(c->socket != NULL) control_socket_end(c->socket);
  c->socket = NULL;
  http_free(&c->req);
  tls_end(c->tls);
  c->tls = NULL;
  close(c->fd);
  c->state = STATE_CLOSED;
}

/* the pending bytes out as far as they go; false: the connection broke */
static bool flush(conn* c, uint32_t now) {
  while(c->out_at < c->out_n) {
    int sent = conn_write(c, c->out + c->out_at, c->out_n - c->out_at);
    if(sent == AGAIN) return true;
    if(sent <= 0) return false;
    c->out_at += (size_t)sent;
    c->active_ms = now;
  }
  c->out_at = 0;
  c->out_n = 0;
  return true;
}

/* --- a request */

/* a refusal (the head, the body or the upgrade), the connection closed
 * after it */
static void refuse(conn* c, int code, const char* message) {
  c->reply.head.is_keep_alive = false;
  sc_api_reply_error(&c->reply, code, message);
  c->state = STATE_REPLY;
}

static void begin_head(conn* c, uint32_t now) {
  c->state = STATE_HEAD;
  sc_http_reset(&c->parser);
  c->since_ms = now;
  c->active_ms = now;
}

/* the request's view for the API's stream calls */
static sc_api_request api_request(const conn* c) {
  sc_api_request request = {
    c->req.method,        c->req.path,
    c->req.query,         c->req.token,
    c->req.if_none_match, c->req.last_event_id,
    c->req.is_websocket,  c->req.body != NULL ? c->req.body : "",
    c->req.nbody};
  return request;
}

/* GET /api/data's Upgrade: its 101, then the data socket */
static void upgrade(conn* c) {
  /* PSA is mbedTLS: one call at a time (tls.h) */
  tls_lock();
  int32_t length =
    sc_ws_handshake_reply(c->req.websocket_key, c->out, sizeof c->out);
  tls_unlock();
  if(length < 0) {
    refuse(c, 400, "a bad Sec-WebSocket-Key");
    return;
  }
  c->socket = control_socket_open();
  if(c->socket == NULL) {
    refuse(c, 503, "too many data sockets without a hello");
    return;
  }
  c->out_at = 0;
  /* safe: length >= 0 */
  c->out_n = (size_t)length;
  set_user_timeout(c->fd, control_alive_ms());
  c->state = STATE_SOCKET;
}

static void dispatch(conn* c, uint32_t now) {
  c->reply.head.is_keep_alive = c->req.is_keep_alive && !c->is_plain_on_tls;
  switch(g_config->route(&c->req, &c->reply, c->is_plain_on_tls)) {
    case SC_API_REPLIED:
      c->state = STATE_REPLY;
      break;
    case SC_API_EVENTS:
      c->state = STATE_EVENTS_OPEN;
      c->since_ms = now;
      break;
    case SC_API_DATA:
      upgrade(c);
      break;
  }
}

static void feed_head(conn* c, uint32_t now) {
  size_t used = 0;
  sc_http_feed_result result = sc_http_feed(
    &c->parser, c->in + c->in_at, c->in_n - c->in_at, &used, &c->request);
  c->in_at += used;
  if(result == SC_HTTP_MORE) return;
  if(result != SC_HTTP_HEAD) {
    refuse(c, (int)result, "bad request");
    return;
  }
  http_fill_request(&c->req, &c->request);
  int code = http_check_length(c->req.path, c->request.content_length);
  if(code != 0) {
    refuse(c, code, "bad request");
    return;
  }
  /* safe: under HTTP_UPLOAD_BODY_MAX (checked) */
  c->body_want = (size_t)c->request.content_length;
  c->req.body = malloc(c->body_want + 1);
  if(c->req.body == NULL) {
    refuse(c, 500, "out of memory");
    return;
  }
  c->req.nbody = 0;
  c->req.body[0] = 0;
  if(c->body_want == 0) {
    dispatch(c, now);
    return;
  }
  c->state = STATE_BODY;
}

static void feed_body(conn* c, uint32_t now) {
  size_t have = c->in_n - c->in_at;
  size_t left = c->body_want - c->req.nbody;
  size_t taken = have < left ? have : left;
  memcpy(c->req.body + c->req.nbody, c->in + c->in_at, taken);
  c->in_at += taken;
  c->req.nbody += taken;
  if(c->req.nbody < c->body_want) return;
  c->req.body[c->body_want] = 0;
  dispatch(c, now);
}

/* the head's and the body's bytes, as far as they have come */
static void take_request(conn* c, uint32_t now) {
  while(c->state == STATE_HEAD || c->state == STATE_BODY) {
    if(c->in_at == c->in_n) {
      int got = conn_read(c, c->in, sizeof c->in);
      if(got == AGAIN) return;
      /* the peer's close (between requests: the connection's end), or
       * it broke */
      if(got <= 0) {
        conn_close(c);
        return;
      }
      c->in_at = 0;
      /* safe: got > 0 */
      c->in_n = (size_t)got;
      c->active_ms = now;
    }
    if(c->state == STATE_HEAD) {
      feed_head(c, now);
    } else {
      feed_body(c, now);
    }
  }
}

/* a reply whole: the next request (kept), or the close */
static void finish_request(conn* c, uint32_t now) {
  http_free(&c->req);
  if(c->reply.head.is_keep_alive == false) {
    conn_close(c);
    return;
  }
  begin_head(c, now);
  /* the next request may have come in the same read */
  take_request(c, now);
}

/* --- a stream's and a socket's bytes in */

static void take_stream(conn* c, uint32_t now) {
  char bytes[SC_WS_UP_BUFFER];
  while(c->state == STATE_EVENTS_OPEN ||
        c->state == STATE_EVENTS ||
        c->state == STATE_SOCKET) {
    int got = conn_read(c, bytes, sizeof bytes);
    if(got == AGAIN) return;
    /* the page closed (a reload), or the connection broke */
    if(got <= 0) {
      conn_close(c);
      return;
    }
    c->active_ms = now;
    /* safe: got > 0; an event stream's page sends nothing: dropped */
    if(c->state == STATE_SOCKET)
      control_socket_received(c->socket, (const uint8_t*)bytes, (size_t)got);
  }
}

/* the https port's first byte, then the handshake */
static void take_tls(conn* c, uint32_t now) {
  if(c->state == STATE_FIRST) {
    switch(tls_peek_first(c->fd)) {
      case TLS_FIRST_WAIT:
        return;
      case TLS_FIRST_GONE:
        conn_close(c);
        return;
      case TLS_FIRST_PLAIN:
        c->is_plain_on_tls = true;
        begin_head(c, now);
        take_request(c, now);
        return;
      case TLS_FIRST_TLS:
        c->tls = tls_start(c->fd);
        if(c->tls == NULL) {
          conn_close(c);
          return;
        }
        c->state = STATE_HANDSHAKE;
        break;
    }
  }
  bool wants_write = false;
  int code = tls_handshake(c->tls, &wants_write);
  c->wants_write = code == TLS_AGAIN && wants_write;
  if(code == TLS_AGAIN) return;
  if(code != 0) {
    conn_close(c);
    return;
  }
  begin_head(c, now);
  /* the request may be in the handshake's last read */
  take_request(c, now);
}

static void take_input(conn* c, uint32_t now) {
  switch(c->state) {
    case STATE_FIRST:
    case STATE_HANDSHAKE:
      take_tls(c, now);
      break;
    case STATE_HEAD:
    case STATE_BODY:
      take_request(c, now);
      break;
    case STATE_EVENTS_OPEN:
    case STATE_EVENTS:
    case STATE_SOCKET:
      take_stream(c, now);
      break;
    case STATE_REPLY:
    case STATE_CLOSING:
    case STATE_CLOSED:
      break;
  }
}

/* --- a connection's bytes out */

/* Its pending bytes sent, then the next pulled while they go at once. */
static void advance(conn* c, uint32_t now) {
  for(;;) {
    if(c->state == STATE_CLOSED) return;
    if(flush(c, now) == false) {
      conn_close(c);
      return;
    }
    /* still pending: the socket's room first */
    if(c->out_n > 0) return;
    int32_t n = 0;
    switch(c->state) {
      case STATE_REPLY:
        n = sc_api_reply_pull(&c->reply, c->out, sizeof c->out);
        if(n == SC_API_PULL_DONE) {
          finish_request(c, now);
          if(c->state == STATE_REPLY ||
             c->state == STATE_EVENTS_OPEN ||
             c->state == STATE_SOCKET) {
            continue;
          }
          return;
        }
        if(n <= 0) {
          conn_close(c);
          return;
        }
        break;
      case STATE_EVENTS_OPEN: {
        sc_api_request request = api_request(c);
        if(control_open_events(&request, now - c->since_ms, &c->reply) ==
           false) {
          return;
        }
        if(c->reply.body == SC_API_BODY_STREAM) {
          set_user_timeout(c->fd,
                           control_alive_ms() / SC_API_HEARTBEATS_PER_ALIVE);
          c->state = STATE_EVENTS;
        } else {
          /* refused (503): the reply, then the close */
          c->state = STATE_REPLY;
        }
        continue;
      }
      case STATE_EVENTS:
        n = control_pull(&c->reply, c->out, sizeof c->out);
        if(n == SC_API_PULL_NOTHING) return;
        if(n < 0) {
          conn_close(c);
          return;
        }
        break;
      case STATE_SOCKET:
        n = control_socket_pull(c->socket, (uint8_t*)c->out, sizeof c->out);
        if(n == 0) return;
        if(n < 0) {
          conn_close(c);
          return;
        }
        break;
      case STATE_CLOSING:
        conn_close(c);
        return;
      case STATE_FIRST:
      case STATE_HANDSHAKE:
      case STATE_HEAD:
      case STATE_BODY:
      case STATE_CLOSED:
        return;
    }
    c->out_at = 0;
    /* safe: n > 0 */
    c->out_n = (size_t)n;
  }
}

/* a stalled handshake, an idle or stalled request, a reply nobody reads */
static void look_at_time(conn* c, uint32_t now) {
  switch(c->state) {
    case STATE_FIRST:
    case STATE_HANDSHAKE:
      if(now - c->since_ms >= TLS_HANDSHAKE_MS) conn_close(c);
      break;
    case STATE_HEAD:
    case STATE_BODY:
    case STATE_REPLY:
    case STATE_CLOSING:
      if(now - c->active_ms >= LOOP_IDLE_MS) conn_close(c);
      break;
    /* the streams' own timers (the heartbeat, the ping, a dead peer's
     * TCP_USER_TIMEOUT) end them */
    case STATE_EVENTS_OPEN:
    case STATE_EVENTS:
    case STATE_SOCKET:
    case STATE_CLOSED:
      break;
  }
}

static bool is_taking_input(const conn* c) {
  switch(c->state) {
    case STATE_FIRST:
    case STATE_HANDSHAKE:
    case STATE_HEAD:
    case STATE_BODY:
    case STATE_EVENTS_OPEN:
    case STATE_EVENTS:
    case STATE_SOCKET:
      return true;
    case STATE_REPLY:
    case STATE_CLOSING:
    case STATE_CLOSED:
      return false;
  }
  return false;
}

static bool is_stream(const conn* c) {
  return c->state == STATE_EVENTS_OPEN ||
         c->state == STATE_EVENTS ||
         c->state == STATE_SOCKET;
}

/* decrypted bytes the socket's poll cannot see */
static bool has_held_input(const conn* c) {
  return c->tls != NULL && is_taking_input(c) && tls_has_pending(c->tls);
}

static void accept_all(uint32_t now) {
  for(;;) {
    int fd;
#if defined(__linux__) && defined(SOCK_NONBLOCK)
    fd = accept4(g_config->listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
    fd = accept(g_config->listen_fd, NULL, NULL);
    if(fd >= 0) {
      fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
      fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
#endif
    if(fd < 0) return;
    /* a reply goes out at once: no Nagle wait for the client's delayed
     * ACK */
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    int slot = -1;
    for(int index = 0; index < LOOP_CONNECTIONS_MAX && slot < 0; index++) {
      if(g_conns[index] == NULL) slot = index;
    }
    conn* c = slot >= 0 ? calloc(1, sizeof *c) : NULL;
    if(c == NULL) {
      close(fd);
      continue;
    }
    c->fd = fd;
    c->since_ms = now;
    c->active_ms = now;
    if(g_config->is_tls) {
      c->state = STATE_FIRST;
    } else {
      begin_head(c, now);
    }
    g_conns[slot] = c;
  }
}

void loop_run(const loop_config* config) {
  /* the turn's poll: the listen socket, the wake pipe, the connections */
  struct pollfd fds[2 + LOOP_CONNECTIONS_MAX];
  conn* polled[2 + LOOP_CONNECTIONS_MAX];
  g_config = config;
  for(;;) {
    int count = 0;
    bool has_stream = false, has_held = false;
    fds[count].fd = config->listen_fd;
    fds[count].events = POLLIN;
    count++;
    fds[count].fd = g_wake[0];
    fds[count].events = POLLIN;
    count++;
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      conn* c = g_conns[index];
      if(c == NULL) continue;
      short events = 0;
      if(is_taking_input(c) && c->wants_write == false) events |= POLLIN;
      if(c->out_n > 0 || c->wants_write) events |= POLLOUT;
      has_stream = has_stream || is_stream(c);
      has_held = has_held || has_held_input(c);
      polled[count] = c;
      fds[count].fd = c->fd;
      fds[count].events = events;
      count++;
    }
    int timeout = has_held ? 0 : has_stream ? STREAM_LOOK_MS : IDLE_LOOK_MS;
    for(int i = 0; i < count; i++) fds[i].revents = 0;
    int ready = poll(fds, (nfds_t)count, timeout);
    if(ready < 0 && errno != EINTR) continue;
    uint32_t now = control_now_ms();
    if(fds[1].revents & POLLIN) drain_wake();
    for(int i = 2; i < count; i++) {
      conn* c = polled[i];
      short revents = fds[i].revents;
      bool is_ready = (revents & (POLLIN | POLLHUP | POLLERR)) != 0 ||
                      (c->wants_write && (revents & POLLOUT) != 0) ||
                      has_held_input(c);
      if(is_ready) take_input(c, now);
      advance(c, now);
      if((revents & POLLERR) != 0 &&
         c->state != STATE_CLOSED &&
         is_taking_input(c) == false) {
        conn_close(c);
      }
      look_at_time(c, now);
    }
    if(fds[0].revents & POLLIN) accept_all(now);
    /* the new ones (nothing read yet: a first try) and the freed */
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      conn* c = g_conns[index];
      if(c == NULL) continue;
      if(c->state == STATE_CLOSED) {
        free(c);
        g_conns[index] = NULL;
      }
    }
    if(config->tick != NULL) config->tick();
  }
}
