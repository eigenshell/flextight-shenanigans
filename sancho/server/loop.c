/* SPDX-License-Identifier: GPL-2.0-or-later */
/* loop.h. Each turn: poll every connection (and the listen socket, and
 * the wake pipe) at once; on the https port, a connection's first byte
 * and its TLS handshake; then libsancho's connection (sc_conn.h) reads
 * what its state takes and pulls its next bytes when its last ones went
 * (the pull is the flow control: a slow page holds its own connection,
 * no one else's); its timers; the tick. */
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
#include "sc_conn.h"
#include "sc_ws.h"
#include "tls.h"

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS (MSG_NOSIGNAL | MSG_DONTWAIT)
#else
#define SEND_FLAGS MSG_DONTWAIT
#endif

/* the loop turns at least this often while a stream or a data socket is
 * open, or a stream asks for its slot (their timers: the heartbeat, the
 * ping, the hello, the linger, the slot's retries) */
#define STREAM_LOOK_MS 50
/* else at least this often (the idle connections, the watchdog) */
#define IDLE_LOOK_MS 1000

typedef enum {
  /* the https port: the first byte decides (TLS, or plain http) */
  PHASE_FIRST,
  PHASE_HANDSHAKE,
  /* the connection's HTTP (sc_conn) */
  PHASE_HTTP
} phase;

typedef struct conn {
  int fd;
  phase phase;
  /* the TLS session (NULL: plain) */
  tls_session* tls;
  /* TLS needs the socket's room before it reads on (or handshakes) */
  bool wants_write;
  /* the connection began (the handshake's limit) */
  uint32_t since_ms;
  sc_conn http;
} conn;

static int g_wake[2] = {-1, -1};
static conn* g_conns[LOOP_CONNECTIONS_MAX];
static const loop_config* g_config;
static sc_conn_config g_http;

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

/* --- a connection's bytes (sc_conn_io) */

static int32_t conn_read(void* context, char* b, size_t n) {
  conn* c = context;
  if(c->tls != NULL) {
    bool wants_write = false;
    int got = tls_read(c->tls, b, n, &wants_write);
    c->wants_write = got == TLS_AGAIN && wants_write;
    return got == TLS_AGAIN ? SC_CONN_AGAIN : got;
  }
  ssize_t got;
  do {
    got = recv(c->fd, b, n, MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  /* safe: a recv is at most n, under 2^31 */
  if(got >= 0) return (int32_t)got;
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_CONN_AGAIN : -1;
}

static int32_t conn_write(void* context, const char* b, size_t n) {
  conn* c = context;
  if(c->tls != NULL) {
    bool wants_write = false;
    int sent = tls_write(c->tls, b, n, &wants_write);
    return sent == TLS_AGAIN ? SC_CONN_AGAIN : sent;
  }
  ssize_t sent;
  do {
    sent = send(c->fd, b, n, SEND_FLAGS);
  } while(sent < 0 && errno == EINTR);
  /* safe: a send is at most n, under 2^31 */
  if(sent >= 0) return (int32_t)sent;
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_CONN_AGAIN : -1;
}

/* data unacknowledged this long breaks the connection: a dead page's
 * stream or socket ends (its bytes wait in our buffer meanwhile) */
static void set_user_timeout(void* context, uint32_t ms) {
#ifdef TCP_USER_TIMEOUT
  conn* c = context;
  unsigned int value = ms;
  setsockopt(c->fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &value, sizeof value);
#else
  (void)context;
  (void)ms;
#endif
}

/* --- the engine's hooks (sc_conn_config) */

static char* body_take(void* context, size_t length) {
  (void)context;
  return malloc(length + 1);
}

static void body_give(void* context, char* body) {
  (void)context;
  free(body);
}

/* PSA is mbedTLS: one call at a time (tls.h) */
static int32_t websocket_reply(const char* key, char* out, size_t capacity) {
  tls_lock();
  int32_t length = sc_ws_handshake_reply(key, out, capacity);
  tls_unlock();
  return length;
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  return g_config->route(request, reply);
}

/* --- a connection */

/* Closed now: its HTTP's state, the TLS session, the socket; freed at
 * the turn's end. */
static void conn_close(conn* c) {
  if(c->phase == PHASE_HTTP) sc_conn_close(&c->http);
  tls_end(c->tls);
  c->tls = NULL;
  if(c->fd >= 0) close(c->fd);
  c->fd = -1;
  c->phase = PHASE_HTTP;
  c->http.state = SC_CONN_CLOSED;
}

static bool is_closed(const conn* c) {
  return c->phase == PHASE_HTTP && c->http.state == SC_CONN_CLOSED;
}

static void begin_http(conn* c, bool is_plain_on_tls, uint32_t now) {
  sc_conn_io io = {conn_read, conn_write, set_user_timeout, c};
  c->phase = PHASE_HTTP;
  sc_conn_begin(&c->http, &g_http, &io, is_plain_on_tls, now);
  /* the request may be in the handshake's last read */
  sc_conn_input(&c->http, now);
}

/* the https port's first byte, then the handshake */
static void take_tls(conn* c, uint32_t now) {
  if(c->phase == PHASE_FIRST) {
    switch(tls_peek_first(c->fd)) {
      case TLS_FIRST_WAIT:
        return;
      case TLS_FIRST_GONE:
        conn_close(c);
        return;
      case TLS_FIRST_PLAIN:
        begin_http(c, true, now);
        return;
      case TLS_FIRST_TLS:
        c->tls = tls_start(c->fd);
        if(c->tls == NULL) {
          conn_close(c);
          return;
        }
        c->phase = PHASE_HANDSHAKE;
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
  begin_http(c, false, now);
}

static void take_input(conn* c, uint32_t now) {
  if(c->phase == PHASE_HTTP) {
    sc_conn_input(&c->http, now);
  } else {
    take_tls(c, now);
  }
}

static void advance(conn* c, uint32_t now) {
  if(c->phase != PHASE_HTTP) return;
  sc_conn_output(&c->http, now);
  if(c->http.state == SC_CONN_CLOSED) conn_close(c);
}

/* a stalled handshake; the HTTP's own (an idle or stalled request, a
 * reply nobody reads) */
static void look_at_time(conn* c, uint32_t now) {
  if(c->phase != PHASE_HTTP) {
    if(now - c->since_ms >= TLS_HANDSHAKE_MS) conn_close(c);
    return;
  }
  sc_conn_look_at_time(&c->http, now);
  if(c->http.state == SC_CONN_CLOSED) conn_close(c);
}

static bool is_taking_input(const conn* c) {
  return c->phase != PHASE_HTTP || sc_conn_is_taking_input(&c->http);
}

static bool is_stream(const conn* c) {
  return c->phase == PHASE_HTTP && sc_conn_is_stream(&c->http);
}

static bool has_output(const conn* c) {
  return c->phase == PHASE_HTTP && sc_conn_has_output(&c->http);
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
    g_conns[slot] = c;
    if(g_config->is_tls) {
      c->phase = PHASE_FIRST;
    } else {
      begin_http(c, false, now);
      /* a request that came with the connection is answered now: this
       * turn's connections were stepped before the accept, and the next
       * poll has nothing to wait for on it (no input taken while it
       * replies, no output yet), so its reply would sit until the loop's
       * idle look (IDLE_LOOK_MS) */
      advance(c, now);
    }
  }
}

void loop_run(const loop_config* config) {
  /* the turn's poll: the listen socket, the wake pipe, the connections */
  struct pollfd fds[2 + LOOP_CONNECTIONS_MAX];
  conn* polled[2 + LOOP_CONNECTIONS_MAX];
  g_config = config;
  memset(&g_http, 0, sizeof g_http);
  g_http.api = config->api;
  g_http.route = route;
  g_http.check_length = http_check_length;
  g_http.body_take = body_take;
  g_http.body_give = body_give;
  g_http.enter = control_enter;
  g_http.leave = control_leave;
  g_http.websocket_reply = websocket_reply;
  g_http.idle_ms = LOOP_IDLE_MS;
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
      if(has_output(c) || c->wants_write) events |= POLLOUT;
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
      if(is_closed(c) == false) advance(c, now);
      if((revents & POLLERR) != 0 &&
         is_closed(c) == false &&
         is_taking_input(c) == false) {
        conn_close(c);
      }
      if(is_closed(c) == false) look_at_time(c, now);
    }
    if(fds[0].revents & POLLIN) accept_all(now);
    /* the new ones (nothing read yet: a first try) and the freed */
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      conn* c = g_conns[index];
      if(c == NULL) continue;
      if(is_closed(c)) {
        conn_close(c);
        free(c);
        g_conns[index] = NULL;
      }
    }
    if(config->tick != NULL) config->tick();
  }
}
