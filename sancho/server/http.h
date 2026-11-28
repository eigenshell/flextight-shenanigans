/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Just enough HTTP/1.1 for one page on a LAN: one request per connection
 * (Connection: close), bodies by Content-Length, files streamed, SSE,
 * and the Upgrade a WebSocket starts with (data_socket.h). */
#ifndef FTWEBD_HTTP_H
#define FTWEBD_HTTP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef int sock_t;

/* A connection: its socket and how its bytes go, plain or TLS (tls.h).
 * Every route reads and writes through it, never the socket, so none
 * knows which. */
typedef struct http_conn http_conn;
/* receive_within: nothing came within the wait (not an error) */
#define HTTP_NOTHING_YET (-2)

typedef struct {
  /* bytes sent (> 0), or -1 */
  int (*send)(http_conn* c, const char* b, size_t n);
  /* bytes read (> 0), 0 at the peer's close, or -1 */
  int (*receive)(http_conn* c, char* b, size_t n);
  /* bytes read (> 0) of what came within wait_ms, HTTP_NOTHING_YET
   * when nothing did, 0 at the peer's close, or -1. Never waits longer
   * (TLS: a record not whole yet is HTTP_NOTHING_YET; mbedTLS keeps its
   * part for the next call) */
  int (*receive_within)(http_conn* c, char* b, size_t n, uint32_t wait_ms);
  /* has the peer closed its side? never waits */
  bool (*closed)(http_conn* c);
} http_io;
struct http_conn {
  sock_t s;
  const http_io* io;
  /* the TLS session (tls.c); NULL plain */
  void* tls;
};
/* send and recv on the socket itself */
extern const http_io http_plain_io;

/* a request body at its longest: the page's focus map lines, focus.txt
 * and dmax.txt are a few KB (Sancho keeps no strip files) */
#define HTTP_BODY_MAX (16 * 1024)
/* the one route with a larger body: the microcode image (64 KiB,
 * FT_MICROCODE_BYTES; microcode.h), up to this */
#define HTTP_UPLOAD_PATH "/setup/microcode"
#define HTTP_UPLOAD_BODY_MAX (64 * 1024)
/* a session token at its longest, NUL included (Sancho's are 32 hex) */
#define HTTP_TOKEN_MAX 72
/* a Sec-WebSocket-Key at its longest, NUL included (a valid one is 24
 * characters) */
#define HTTP_WEBSOCKET_KEY_MAX 32

typedef struct {
  http_conn* s;
  char method[8];
  char path[512];   /* decoded, without the query */
  char query[2048]; /* raw */
  char last_event_id[24];
  char if_none_match[48];
  char host[256];             /* the Host header ("" = none) */
  char target[2560];          /* raw, with the query */
  char token[HTTP_TOKEN_MAX]; /* X-Sancho-Token, else the query's
                                 token= (EventSource); "" = none */
  bool is_websocket;          /* an Upgrade to a WebSocket: Upgrade:
                                 websocket, Connection: upgrade,
                                 Sec-WebSocket-Version: 13, a key */
  char websocket_key[HTTP_WEBSOCKET_KEY_MAX]; /* its Sec-WebSocket-Key
                                                 ("" = none) */
  char* body; /* NUL-terminated, malloc'd (or NULL) */
  size_t nbody;
} http_req;

/* reads the request head and body (HTTP_BODY_MAX, HTTP_UPLOAD_BODY_MAX
 * on HTTP_UPLOAD_PATH; longer: 413); 0, or an HTTP status to answer
 * with */
int http_read(http_req* r);
void http_free(http_req* r);

int http_send_all(http_conn* s, const char* b, size_t n);
void http_send(http_conn* s, int code, const char* type, const char* body,
               size_t n);
/* a reply's head at its longest, NUL included */
#define HTTP_HEAD_MAX 256
/* http_send's head for a body of n bytes into head, for a body sent in
 * pieces after it (http_send_all): its length, or -1 */
int http_format_head(char head[HTTP_HEAD_MAX], int code, const char* type,
                     size_t n);
/* body = printf(fmt, ...) as application/json */
void http_json(http_conn* s, int code, const char* fmt, ...);
/* an error's text at its longest, NUL included (longer: cut) */
#define HTTP_ERROR_MAX 256
/* {"error": msg} */
void http_error(http_conn* s, int code, const char* msg);
/* a whole file, its type from the extension; 404 if missing */
void http_file(http_conn* s, const char* path);
/* the page's own files (www): revalidated by ETag (size and mtime),
 * 304 when inm (the request's If-None-Match) still matches, so the
 * browser keeps ftweb.wasm and asks only whether it changed */
void http_static(http_conn* s, const char* path, const char* inm);
/* 301 to location (the plain port's answer: the https URL) */
void http_redirect(http_conn* s, const char* location);
/* the peer closed its side (a page gone or reloaded); never waits */
bool http_peer_closed(http_conn* s);
/* starts an event stream (text/event-stream, no length) */
int http_sse_head(http_conn* s);
/* an event stream's socket gives up on a peer that stopped answering:
 * a send blocked limit_ms fails, and data unacknowledged for limit_ms
 * breaks the connection (TCP_USER_TIMEOUT),
 * so a dead Wi-Fi client's stream ends within about two keep-alives */
void http_sse_limits(http_conn* s, unsigned long limit_ms);

/* key's value from a=1&b=2 (query or form body), URL-decoded; 0 or -1 */
int http_param(const char* qs, const char* key, char* out, size_t n);

#endif
