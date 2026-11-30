/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's API on any platform (the Pico port, Part D): one connection's
 * HTTP/1.1, as a state machine a transport steps. The request's head
 * (sc_http) and its body, the route, the reply pulled and sent (the pull
 * is the flow control: a slow page holds its own connection, no one
 * else's), keep-alive, an event stream asking for its slot and then
 * streaming, the data socket after its 101. The transport owns the
 * socket and any TLS: it reads and writes through sc_conn_io (plain
 * bytes: TLS is under it), steps the connection when it may read or
 * write, and closes its socket once the connection is closed. ftwebd's
 * poll loop (sancho/server/loop.c) and the Pico's lwIP server
 * (sancho/pico/sc_pico_server.c) are its transports. Pure C99: no I/O;
 * the body's memory comes from the config. */
#ifndef SC_CONN_H
#define SC_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_http.h"

/* a read or a write that would wait (sc_conn_io) */
#define SC_CONN_AGAIN (-2)

/* bytes read at a time, kept for the head or the body (or the next
 * request: a kept connection's) */
#ifndef SC_CONN_IN_BYTES
#define SC_CONN_IN_BYTES 2048
#endif
/* a pull's buffer: a reply goes out in writes of up to this (at least a
 * pull's least, SC_API_PULL_MIN) */
#ifndef SC_CONN_OUT_BYTES
#define SC_CONN_OUT_BYTES 16384
#endif

/* A request as a route sees it: its head (sc_http's, good until the
 * next request), its body (NUL-terminated; "" none). */
typedef struct sc_conn_request {
  const sc_http_request* head;
  const char* body;
  size_t body_length;
  /* plain http where https is served: one redirect, then the close */
  bool is_plain_on_tls;
} sc_conn_request;

/* The request's reply (the transport's own routes, then Sancho's API). */
typedef sc_api_route_result sc_conn_route_function(
  void* context, const sc_conn_request* request, sc_api_reply* reply);

/* What every connection of a transport shares. */
typedef struct sc_conn_config {
  sc_api* api;
  sc_conn_route_function* route;
  void* route_context;
  /* Is a body of length bytes taken on path? 0, or the status to refuse
   * it with (413). */
  int (*check_length)(const char* path, uint64_t length);
  /* the body's memory (length bytes and its NUL): NULL, none now (a
   * 503) */
  char* (*body_take)(void* context, size_t length);
  void (*body_give)(void* context, char* body);
  void* body_context;
  /* around each call into the API (ftwebd's lock); NULL: nothing */
  void (*enter)(void);
  void (*leave)(void);
  /* the Upgrade's 101 for key into out (sc_ws_handshake_reply, under
   * whatever lock its crypto needs): its length, or -1 */
  int32_t (*websocket_reply)(const char* key, char* out, size_t capacity);
  /* a kept connection closes when its next request does not start
   * within this (nor a request's head or body stalls longer, nor a
   * reply goes unread) */
  uint32_t idle_ms;
} sc_conn_config;

/* The transport's bytes, plain (TLS is under them). */
typedef struct sc_conn_io {
  /* up to n bytes into b: their count; 0, the peer closed;
   * SC_CONN_AGAIN, none now; -1, it broke */
  int32_t (*read)(void* context, char* b, size_t n);
  /* up to n bytes of b sent: their count; SC_CONN_AGAIN, no room now;
   * -1, it broke */
  int32_t (*write)(void* context, const char* b, size_t n);
  /* unacknowledged data this long breaks the connection (a stream's
   * dead page, TCP_USER_TIMEOUT); NULL: the transport has none */
  void (*set_timeout)(void* context, uint32_t ms);
  void* context;
} sc_conn_io;

typedef enum sc_conn_state {
  /* a request's head, its body */
  SC_CONN_HEAD,
  SC_CONN_BODY,
  /* a reply pulled and sent; then the next request, or the close */
  SC_CONN_REPLY,
  /* an event stream asking for its slot, the stream */
  SC_CONN_EVENTS_OPEN,
  SC_CONN_EVENTS,
  /* the data socket (its 101 first) */
  SC_CONN_SOCKET,
  /* closed: the transport closes its socket and frees the connection */
  SC_CONN_CLOSED
} sc_conn_state;

typedef struct sc_conn {
  const sc_conn_config* config;
  sc_conn_io io;
  sc_conn_state state;
  bool is_plain_on_tls;
  /* the state began; the last bytes read or written */
  uint32_t since_ms;
  uint32_t active_ms;
  /* an event stream has asked for its slot (since_ms: its first ask) */
  bool has_asked_events;
  /* read, not yet the head's or the body's */
  char in[SC_CONN_IN_BYTES];
  size_t in_at, in_n;
  sc_http_parser parser;
  sc_http_request request;
  /* the body (config's memory; NULL none yet) */
  char* body;
  size_t body_length, body_want;
  sc_api_reply reply;
  sc_api_socket* socket;
  /* being sent */
  char out[SC_CONN_OUT_BYTES];
  size_t out_at, out_n;
} sc_conn;

/* A connection ready for its first request. is_plain_on_tls: plain http
 * where https is served (one redirect, then the close). */
void sc_conn_begin(sc_conn* conn, const sc_conn_config* config,
                   const sc_conn_io* io, bool is_plain_on_tls, uint32_t now);

/* Its bytes in, as far as its state takes them (call it when the
 * transport has bytes, or may: a read that would wait is fine). */
void sc_conn_input(sc_conn* conn, uint32_t now);

/* Its pending bytes sent, then the next pulled while they go at once
 * (call it every turn: a stream's next bytes, its timers). */
void sc_conn_output(sc_conn* conn, uint32_t now);

/* A stalled request, an idle connection, a reply nobody reads: closed. */
void sc_conn_look_at_time(sc_conn* conn, uint32_t now);

/* Closed now: the reply's state ended (an event stream's slot), the data
 * socket's, the body given back. The transport closes its socket. */
void sc_conn_close(sc_conn* conn);

/* It reads in its state (else the transport need not ask). */
bool sc_conn_is_taking_input(const sc_conn* conn);

/* An event stream or the data socket (their timers want a turn every
 * few tens of ms). */
bool sc_conn_is_stream(const sc_conn* conn);

/* Kept alive between requests, nothing of the next one come yet: the
 * one a transport short of connections may close first. */
bool sc_conn_is_idle(const sc_conn* conn);

/* Bytes wait for the transport's room. */
bool sc_conn_has_output(const sc_conn* conn);

#endif
