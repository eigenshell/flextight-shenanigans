/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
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

#define STREAM_POLL_TIMEOUT_MS 50
#define IDLE_POLL_TIMEOUT_MS 1000
#define LISTEN_AND_WAKE_FDS 2
#define LISTEN_FD_INDEX 0
#define WAKE_FD_INDEX 1

typedef enum {
  PHASE_FIRST_BYTE_DECIDES_TLS_OR_PLAIN,
  PHASE_HANDSHAKE,
  PHASE_HTTP
} phase;

typedef struct conn {
  int fd;
  phase phase;
  tls_session* tls_or_null;
  bool is_tls_waiting_for_room_to_write;
  uint32_t began_ms;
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
  ssize_t ignored_a_full_pipe_is_woken_already = write(g_wake[1], &byte, 1);
  (void)ignored_a_full_pipe_is_woken_already;
}

void loop_wake_hook(void* unused_context) {
  (void)unused_context;
  loop_wake();
}

static void drain_wake(void) {
  char bytes[64];
  while(read(g_wake[0], bytes, sizeof bytes) > 0) {
  }
}

static int32_t count_or_broken(ssize_t count) {
  if(count > INT32_MAX) return SC_CONN_BROKEN;
  return (int32_t)count;
}

static int32_t conn_read(void* context, char* b, size_t n) {
  conn* c = context;
  if(c->tls_or_null != NULL) {
    bool wants_write = false;
    int got = tls_read(c->tls_or_null, b, n, &wants_write);
    c->is_tls_waiting_for_room_to_write = got == TLS_AGAIN && wants_write;
    return got == TLS_AGAIN ? SC_CONN_AGAIN : got;
  }
  ssize_t got;
  do {
    got = recv(c->fd, b, n, MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got >= 0) return count_or_broken(got);
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_CONN_AGAIN
                                                 : SC_CONN_BROKEN;
}

static int32_t conn_write(void* context, const char* b, size_t n) {
  conn* c = context;
  if(c->tls_or_null != NULL) {
    bool wants_write = false;
    int sent = tls_write(c->tls_or_null, b, n, &wants_write);
    return sent == TLS_AGAIN ? SC_CONN_AGAIN : sent;
  }
  ssize_t sent;
  do {
    sent = send(c->fd, b, n, SEND_FLAGS);
  } while(sent < 0 && errno == EINTR);
  if(sent >= 0) return count_or_broken(sent);
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_CONN_AGAIN
                                                 : SC_CONN_BROKEN;
}

static void break_connection_after_unacknowledged_ms(void* context,
                                                     uint32_t ms) {
#ifdef TCP_USER_TIMEOUT
  conn* c = context;
  unsigned int value = ms;
  setsockopt(c->fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &value, sizeof value);
#else
  (void)context;
  (void)ms;
#endif
}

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

static void conn_close(conn* c) {
  if(c->phase == PHASE_HTTP) sc_conn_close(&c->http);
  tls_end(c->tls_or_null);
  c->tls_or_null = NULL;
  if(c->fd >= 0) close(c->fd);
  c->fd = -1;
  c->phase = PHASE_HTTP;
  c->http.state = SC_CONN_CLOSED;
}

static bool is_closed(const conn* c) {
  return c->phase == PHASE_HTTP && c->http.state == SC_CONN_CLOSED;
}

static void begin_http(conn* c, bool is_plain_on_tls, uint32_t now) {
  sc_conn_io io = {conn_read, conn_write,
                   break_connection_after_unacknowledged_ms, c};
  c->phase = PHASE_HTTP;
  sc_conn_begin(&c->http, &g_http, &io, is_plain_on_tls, now);
  /* the request may be in the handshake's last read */
  sc_conn_input(&c->http, now);
}

static void take_first_byte_then_handshake(conn* c, uint32_t now) {
  if(c->phase == PHASE_FIRST_BYTE_DECIDES_TLS_OR_PLAIN) {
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
        c->tls_or_null = tls_start(c->fd);
        if(c->tls_or_null == NULL) {
          conn_close(c);
          return;
        }
        c->phase = PHASE_HANDSHAKE;
        break;
    }
  }
  bool wants_write = false;
  int code = tls_handshake(c->tls_or_null, &wants_write);
  c->is_tls_waiting_for_room_to_write = code == TLS_AGAIN && wants_write;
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
    take_first_byte_then_handshake(c, now);
  }
}

static void advance(conn* c, uint32_t now) {
  if(c->phase != PHASE_HTTP) return;
  sc_conn_output(&c->http, now);
  if(c->http.state == SC_CONN_CLOSED) conn_close(c);
}

static void close_if_timed_out(conn* c, uint32_t now) {
  if(c->phase != PHASE_HTTP) {
    if(now - c->began_ms >= TLS_FIRST_BYTE_AND_HANDSHAKE_MAX_MS) conn_close(c);
    return;
  }
  sc_conn_close_if_stalled(&c->http, now);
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

static bool has_decrypted_input_poll_cannot_see(const conn* c) {
  return c->tls_or_null != NULL &&
         is_taking_input(c) &&
         tls_has_pending(c->tls_or_null);
}

static void send_replies_without_nagle_delay(int fd) {
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
}

static void accept_all(uint32_t now) {
  for(;;) {
    int fd;
#if defined(__linux__) && defined(SOCK_NONBLOCK)
    fd = accept4(g_config->listening_nonblocking_fd, NULL, NULL,
                 SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
    fd = accept(g_config->listening_nonblocking_fd, NULL, NULL);
    if(fd >= 0) {
      fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
      fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
#endif
    if(fd < 0) return;
    send_replies_without_nagle_delay(fd);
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
    c->began_ms = now;
    g_conns[slot] = c;
    if(g_config->is_tls) {
      c->phase = PHASE_FIRST_BYTE_DECIDES_TLS_OR_PLAIN;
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
  struct pollfd fds[LISTEN_AND_WAKE_FDS + LOOP_CONNECTIONS_MAX];
  conn* polled[LISTEN_AND_WAKE_FDS + LOOP_CONNECTIONS_MAX];
  g_config = config;
  memset(&g_http, 0, sizeof g_http);
  g_http.api = config->api;
  g_http.route = route;
  g_http.body_refusal_status_or_0 = http_check_length;
  g_http.take_body_memory_or_null = body_take;
  g_http.give_body_memory = body_give;
  g_http.enter = control_enter;
  g_http.leave = control_leave;
  g_http.websocket_reply = websocket_reply;
  g_http.idle_close_ms = LOOP_KEPT_CONNECTION_IDLE_MS;
  for(;;) {
    int count = 0;
    bool has_stream = false, has_held = false;
    fds[count].fd = config->listening_nonblocking_fd;
    fds[count].events = POLLIN;
    count++;
    fds[count].fd = g_wake[0];
    fds[count].events = POLLIN;
    count++;
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      conn* c = g_conns[index];
      if(c == NULL) continue;
      short events = 0;
      if(is_taking_input(c) && c->is_tls_waiting_for_room_to_write == false)
        events |= POLLIN;
      if(has_output(c) || c->is_tls_waiting_for_room_to_write)
        events |= POLLOUT;
      has_stream = has_stream || is_stream(c);
      has_held = has_held || has_decrypted_input_poll_cannot_see(c);
      polled[count] = c;
      fds[count].fd = c->fd;
      fds[count].events = events;
      count++;
    }
    int timeout = has_held     ? 0
                  : has_stream ? STREAM_POLL_TIMEOUT_MS
                               : IDLE_POLL_TIMEOUT_MS;
    for(int i = 0; i < count; i++) fds[i].revents = 0;
    int ready = poll(fds, (nfds_t)count, timeout);
    if(ready < 0 && errno != EINTR) continue;
    uint32_t now = control_now_ms();
    if(fds[WAKE_FD_INDEX].revents & POLLIN) drain_wake();
    for(int i = LISTEN_AND_WAKE_FDS; i < count; i++) {
      conn* c = polled[i];
      short revents = fds[i].revents;
      bool is_ready =
        (revents & (POLLIN | POLLHUP | POLLERR)) != 0 ||
        (c->is_tls_waiting_for_room_to_write && (revents & POLLOUT) != 0) ||
        has_decrypted_input_poll_cannot_see(c);
      if(is_ready) take_input(c, now);
      if(is_closed(c) == false) advance(c, now);
      if((revents & POLLERR) != 0 &&
         is_closed(c) == false &&
         is_taking_input(c) == false) {
        conn_close(c);
      }
      if(is_closed(c) == false) close_if_timed_out(c, now);
    }
    if(fds[LISTEN_FD_INDEX].revents & POLLIN) accept_all(now);
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      conn* c = g_conns[index];
      if(c == NULL) continue;
      if(is_closed(c)) {
        conn_close(c);
        free(c);
        g_conns[index] = NULL;
      }
    }
    if(config->tick_every_turn != NULL) config->tick_every_turn();
  }
}
