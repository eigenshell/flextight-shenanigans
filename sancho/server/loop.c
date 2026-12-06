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
#include "sc_conn.h"
#include "sc_tls.h"

#define SEND_FLAGS (MSG_NOSIGNAL | MSG_DONTWAIT)
#define FIRST_BYTE_AND_HANDSHAKE_MAX_MS 10000
#define TLS_RECORD_TYPE_HANDSHAKE 0x16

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

typedef enum {
  FIRST_BYTE_NOT_YET,
  FIRST_BYTE_OF_TLS,
  FIRST_BYTE_OF_PLAIN_HTTP,
  FIRST_BYTE_NEVER_THE_PEER_LEFT
} first_byte;

typedef struct conn {
  int fd;
  phase phase;
  bool is_tls;
  sc_tls_session tls;
  bool is_tls_waiting_for_room_to_write;
  uint32_t began_ms;
  short revents;
  sc_conn http;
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

static int32_t send_tls_bytes(void* context, const uint8_t* bytes, size_t n) {
  conn* c = context;
  ssize_t sent;
  do {
    sent = send(c->fd, bytes, n, SEND_FLAGS);
  } while(sent < 0 && errno == EINTR);
  if(sent >= 0) return count_or_broken(sent);
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_TLS_AGAIN : -1;
}

static int32_t receive_tls_bytes(void* context, uint8_t* bytes, size_t n) {
  conn* c = context;
  ssize_t got;
  do {
    got = recv(c->fd, bytes, n, MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got >= 0) return count_or_broken(got);
  return errno == EAGAIN || errno == EWOULDBLOCK ? SC_TLS_AGAIN : -1;
}

static int32_t conn_read(void* context, char* b, size_t n) {
  conn* c = context;
  if(c->is_tls) {
    bool wants_write = false;
    int32_t got = sc_tls_session_read(&c->tls, b, n, &wants_write);
    c->is_tls_waiting_for_room_to_write = got == SC_TLS_AGAIN && wants_write;
    return got == SC_TLS_AGAIN ? SC_CONN_AGAIN : got;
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
  if(c->is_tls) {
    bool wants_write = false;
    int32_t sent = sc_tls_session_write(&c->tls, b, n, &wants_write);
    return sent == SC_TLS_AGAIN ? SC_CONN_AGAIN : sent;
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

static void conn_close(conn* c) {
  if(c->phase == PHASE_HTTP) sc_conn_close(&c->http);
  sc_tls_session_end(&c->tls, true);
  c->is_tls = false;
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
  sc_conn_begin(&c->http, g_config->connection, &io, is_plain_on_tls, now);
}

static first_byte peek_the_first_byte(int fd) {
  unsigned char first;
  ssize_t got;
  do {
    got = recv(fd, &first, 1, MSG_PEEK | MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got == 1) {
    return first == TLS_RECORD_TYPE_HANDSHAKE ? FIRST_BYTE_OF_TLS
                                              : FIRST_BYTE_OF_PLAIN_HTTP;
  }
  if(got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return FIRST_BYTE_NOT_YET;
  return FIRST_BYTE_NEVER_THE_PEER_LEFT;
}

static void start_tls(conn* c) {
  sc_tls_bio bio = {send_tls_bytes, receive_tls_bytes, c};
  if(sc_tls_session_start(&c->tls, &bio) != 0) {
    conn_close(c);
    return;
  }
  c->is_tls = true;
  c->phase = PHASE_HANDSHAKE;
}

static void take_first_byte_then_handshake(conn* c, uint32_t now) {
  if(c->phase == PHASE_FIRST_BYTE_DECIDES_TLS_OR_PLAIN) {
    switch(peek_the_first_byte(c->fd)) {
      case FIRST_BYTE_NOT_YET:
        return;
      case FIRST_BYTE_NEVER_THE_PEER_LEFT:
        conn_close(c);
        return;
      case FIRST_BYTE_OF_PLAIN_HTTP:
        begin_http(c, true, now);
        return;
      case FIRST_BYTE_OF_TLS:
        start_tls(c);
        if(c->is_tls == false) return;
        break;
    }
  }
  bool wants_write = false;
  int32_t code = sc_tls_session_handshake(&c->tls, &wants_write);
  c->is_tls_waiting_for_room_to_write = code == SC_TLS_AGAIN && wants_write;
  if(code == SC_TLS_AGAIN) return;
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
    if(now - c->began_ms >= FIRST_BYTE_AND_HANDSHAKE_MAX_MS) conn_close(c);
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
  return c->is_tls && is_taking_input(c) && sc_tls_session_has_pending(&c->tls);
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
    c->revents = POLLIN;
    g_conns[slot] = c;
    if(g_config->is_tls) {
      c->phase = PHASE_FIRST_BYTE_DECIDES_TLS_OR_PLAIN;
    } else {
      begin_http(c, false, now);
    }
  }
}

static void step(conn* c, uint32_t now) {
  short revents = c->revents;
  c->revents = 0;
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

void loop_drop_handshakes(void) {
  for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
    conn* c = g_conns[index];
    if(c != NULL && c->phase == PHASE_HANDSHAKE) conn_close(c);
  }
}

uint32_t loop_connections_in_use(void) {
  uint32_t in_use = 0;
  for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
    if(g_conns[index] != NULL) in_use++;
  }
  return in_use;
}

void loop_run(const loop_config* config) {
  struct pollfd fds[LISTEN_AND_WAKE_FDS + LOOP_CONNECTIONS_MAX];
  conn* polled[LISTEN_AND_WAKE_FDS + LOOP_CONNECTIONS_MAX];
  g_config = config;
  uint32_t ms_until_tick_due = LOOP_NO_TICK_DUE;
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
    if(ms_until_tick_due < (uint32_t)timeout) timeout = (int)ms_until_tick_due;
    for(int i = 0; i < count; i++) fds[i].revents = 0;
    int ready = poll(fds, (nfds_t)count, timeout);
    if(ready < 0 && errno != EINTR) continue;
    uint32_t now = control_now_ms();
    if(fds[WAKE_FD_INDEX].revents & POLLIN) drain_wake();
    for(int i = LISTEN_AND_WAKE_FDS; i < count; i++) {
      polled[i]->revents = fds[i].revents;
    }
    if(fds[LISTEN_FD_INDEX].revents & POLLIN) accept_all(now);
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      if(g_conns[index] != NULL) step(g_conns[index], now);
    }
    for(int index = 0; index < LOOP_CONNECTIONS_MAX; index++) {
      conn* c = g_conns[index];
      if(c == NULL) continue;
      if(is_closed(c)) {
        conn_close(c);
        free(c);
        g_conns[index] = NULL;
      }
    }
    if(config->tick_then_ms_until_next != NULL)
      ms_until_tick_due = config->tick_then_ms_until_next();
  }
}
