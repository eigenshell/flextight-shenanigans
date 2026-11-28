/* SPDX-License-Identifier: GPL-2.0-or-later */
/* HTTP/1.1 for Sancho's API on any platform (the Pico port, Part B): a
 * request's head parsed as its bytes come, in place in the connection's
 * head buffer, and a reply's head formatted. Just what the page sends:
 * the request line, the headers below, a body by Content-Length (only
 * its length here: the caller reads it and holds it to its route's cap,
 * 413), keep-alive unless the request says Connection: close (HTTP/1.1;
 * HTTP/1.0 closes). Pure C99: no I/O, no heap. */
#ifndef SC_HTTP_H
#define SC_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* a request's head at its longest (the request line and every header):
 * a browser's is under 1 KB; longer: 431 */
#define SC_HTTP_HEAD_MAX 2048
/* the decoded path at its longest, NUL included (longer: 400) */
#define SC_HTTP_PATH_MAX 512
/* a session token at its longest, NUL included (Sancho's are 32 hex) */
#define SC_HTTP_TOKEN_MAX 72
/* Content-Length at its largest (a larger one: 400) */
#define SC_HTTP_LENGTH_MAX 0x7fffffffu
/* sc_http_head's length when the reply has none: an event stream, read
 * until the connection closes */
#define SC_HTTP_NO_LENGTH UINT64_MAX

/* What sc_http_feed did. */
typedef enum sc_http_feed_result {
  /* every byte used, the head not whole yet */
  SC_HTTP_MORE = 0,
  /* the head is whole: the request is filled */
  SC_HTTP_HEAD = 1,
  /* answer with this status and close: a bad request line or value */
  SC_HTTP_BAD = 400,
  /* answer with this status and close: a head over SC_HTTP_HEAD_MAX */
  SC_HTTP_TOO_LARGE = 431
} sc_http_feed_result;

/* One request's head. The pointers are into the parser's head buffer
 * (each NUL-terminated, "" when the request has none) and stay good
 * until sc_http_reset. */
typedef struct sc_http_request {
  const char* method;
  /* the target as sent, with its query */
  const char* target;
  /* the target's path, %-decoded (a NUL or a bad escape: 400) */
  char path[SC_HTTP_PATH_MAX];
  /* the raw query, after '?' */
  const char* query;
  const char* host;
  const char* last_event_id;
  const char* if_none_match;
  /* X-Sancho-Token, else the query's token= (EventSource cannot send a
   * header), decoded; "" none */
  char token[SC_HTTP_TOKEN_MAX];
  /* an Upgrade to a WebSocket: Upgrade: websocket, Connection: upgrade,
   * Sec-WebSocket-Version: 13 and a Sec-WebSocket-Key */
  bool is_websocket;
  const char* websocket_key;
  /* the body's bytes (Content-Length; 0 none) */
  uint32_t content_length;
  /* the connection takes the next request after this one's reply */
  bool is_keep_alive;
} sc_http_request;

/* A connection's request head as its bytes come. */
typedef struct sc_http_parser {
  char head[SC_HTTP_HEAD_MAX];
  /* bytes of head held */
  size_t length;
} sc_http_parser;

/* Ready for a request (the next one on a kept-alive connection). */
void sc_http_reset(sc_http_parser* parser);

/* bytes[0..n) into the head. *used: how many of them the head took (the
 * rest is the body, or whatever follows). Returns SC_HTTP_MORE,
 * SC_HTTP_HEAD (request filled), or a status to answer with and close
 * (SC_HTTP_BAD, SC_HTTP_TOO_LARGE). */
sc_http_feed_result sc_http_feed(sc_http_parser* parser, const char* bytes,
                                 size_t n, size_t* used,
                                 sc_http_request* request);

/* query's key= value, %- and '+'-decoded, into out (n bytes). 0, or -1
 * when there is none or it does not fit. */
int sc_http_param(const char* query, const char* key, char* out, size_t n);

/* a status's reason phrase ("OK", "Not Found", ...; "Error" else) */
const char* sc_http_reason(int code);

/* What a reply's head says. */
typedef struct sc_http_head {
  int code;
  /* Content-Type; NULL none */
  const char* type;
  /* Content-Length; SC_HTTP_NO_LENGTH none (an event stream: it
   * closes the connection) */
  uint64_t length;
  /* Cache-Control; NULL none */
  const char* cache;
  /* ETag, Location, Content-Encoding; NULL none */
  const char* etag;
  const char* location;
  const char* encoding;
  /* Connection: keep-alive, else close */
  bool is_keep_alive;
  /* Transfer-Encoding: chunked (length SC_HTTP_NO_LENGTH: a body of
   * unknown length that keeps the connection) */
  bool is_chunked;
} sc_http_head;

/* head's text into out (capacity, NUL-terminated). Returns its length,
 * or -1 when it does not fit. */
int32_t sc_http_format_head(const sc_http_head* head, char* out,
                            size_t capacity);

#endif
