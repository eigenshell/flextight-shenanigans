/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftwebd's HTTP on POSIX, around libsancho's (sc_http: the head parsed,
 * sc_api_reply: replies pulled): a request as ftwebd's own routes read
 * it, the body's limits, and the page's files as replies read a piece
 * at a time from disk. The connections themselves are the loop's
 * (loop.h). */
#ifndef FTWEBD_HTTP_H
#define FTWEBD_HTTP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api_reply.h"
#include "sc_http.h"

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
  char method[8];
  char path[512];   /* decoded, without the query */
  char query[2048]; /* raw */
  char last_event_id[24];
  char if_none_match[48];
  char host[256];             /* the Host header ("" = none) */
  char target[2560];          /* raw, with the query */
  char token[HTTP_TOKEN_MAX]; /* X-Sancho-Token, else the query's
                                 token= (EventSource); "" = none */
  bool is_keep_alive;         /* HTTP/1.1 without Connection: close */
  bool is_websocket;          /* an Upgrade to a WebSocket: Upgrade:
                                 websocket, Connection: upgrade,
                                 Sec-WebSocket-Version: 13, a key */
  char websocket_key[HTTP_WEBSOCKET_KEY_MAX]; /* its Sec-WebSocket-Key
                                                 ("" = none) */
  char* body; /* NUL-terminated, malloc'd (or NULL) */
  size_t nbody;
} http_req;

/* r's head from a parsed one (its strings copied); no body yet */
void http_fill_request(http_req* r, const sc_http_request* request);

/* Is a body of length bytes taken on path? 0, or 413 (HTTP_BODY_MAX;
 * HTTP_UPLOAD_BODY_MAX on HTTP_UPLOAD_PATH). */
int http_check_length(const char* path, uint64_t length);

/* r's body freed */
void http_free(http_req* r);

/* a whole file, its type from the extension, no-store; 404 if missing */
void http_reply_file(sc_api_reply* reply, const char* path);
/* the page's own files (www): revalidated by ETag (size and mtime),
 * 304 when inm (the request's If-None-Match) still matches, so the
 * browser keeps ftweb.wasm and asks only whether it changed */
void http_reply_static(sc_api_reply* reply, const char* path, const char* inm);

#endif
