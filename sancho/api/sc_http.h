/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_HTTP_H
#define SC_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SC_HTTP_HEAD_MAX 2048
#define SC_HTTP_PATH_MAX 512
#define SC_HTTP_TOKEN_MAX 72
#define SC_HTTP_LENGTH_MAX 0x7fffffffu
#define SC_HTTP_NO_LENGTH UINT64_MAX
#define SC_HTTP_BAD_REQUEST_MESSAGE "bad request"
#define SC_HTTP_CHUNKED_BODY_MESSAGE "chunked bodies are not supported"

typedef enum sc_http_feed_result {
  SC_HTTP_MORE,
  SC_HTTP_HEAD,
  SC_HTTP_BAD,
  SC_HTTP_TOO_LARGE,
  SC_HTTP_CHUNKED_BODY
} sc_http_feed_result;

typedef struct sc_http_refusal {
  int code;
  const char* message;
} sc_http_refusal;

typedef struct sc_http_request {
  const char* method;
  const char* raw_target;
  char decoded_path[SC_HTTP_PATH_MAX];
  const char* raw_query;
  const char* host;
  const char* last_event_id;
  const char* if_none_match;
  char token[SC_HTTP_TOKEN_MAX];
  bool is_websocket;
  const char* websocket_key;
  uint32_t content_length;
  bool is_keep_alive;
} sc_http_request;

typedef struct sc_http_parser {
  char head[SC_HTTP_HEAD_MAX];
  size_t length;
} sc_http_parser;

void sc_http_reset(sc_http_parser* parser);

sc_http_feed_result sc_http_feed(sc_http_parser* parser, const char* bytes,
                                 size_t n, size_t* used,
                                 sc_http_request* request);

sc_http_refusal sc_http_refusal_of(sc_http_feed_result refused);

int sc_http_param(const char* query, const char* key, char* value_out,
                  size_t value_capacity);

const char* sc_http_reason(int code);

typedef struct sc_http_head {
  int code;
  const char* type;
  uint64_t length;
  const char* cache;
  const char* etag;
  const char* location;
  const char* encoding;
  bool is_keep_alive;
  bool is_chunked;
} sc_http_head;

int32_t sc_http_format_head(const sc_http_head* head, char* out,
                            size_t capacity);

#endif
