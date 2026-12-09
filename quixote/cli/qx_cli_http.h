/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_HTTP_H
#define QX_CLI_HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_CLI_HTTP_HEAD_BYTES_MAX 8192
#define QX_CLI_HTTP_CHUNK_LINE_BYTES_MAX 64

typedef int32_t qx_cli_http_body_function(void* context, const uint8_t* bytes,
                                          size_t length, ft_err* error);

typedef enum qx_cli_http_progress {
  QX_CLI_HTTP_WANTS_MORE,
  QX_CLI_HTTP_REPLY_WHOLE,
  QX_CLI_HTTP_REPLY_BROKEN
} qx_cli_http_progress;

typedef enum qx_cli_http_part {
  QX_CLI_HTTP_PART_HEAD,
  QX_CLI_HTTP_PART_BODY_OF_KNOWN_LENGTH,
  QX_CLI_HTTP_PART_BODY_UNTIL_CLOSE,
  QX_CLI_HTTP_PART_CHUNK_SIZE_LINE,
  QX_CLI_HTTP_PART_CHUNK_DATA,
  QX_CLI_HTTP_PART_CHUNK_DATA_END,
  QX_CLI_HTTP_PART_TRAILER_LINE,
  QX_CLI_HTTP_PART_NONE_LEFT
} qx_cli_http_part;

typedef struct qx_cli_http_reply_reader {
  qx_cli_http_part part;
  char head[QX_CLI_HTTP_HEAD_BYTES_MAX];
  size_t head_length;
  char line[QX_CLI_HTTP_CHUNK_LINE_BYTES_MAX];
  size_t line_length;
  int32_t status_code;
  bool is_chunked;
  bool has_content_length;
  uint64_t content_length;
  bool does_the_server_close;
  uint64_t body_bytes_left;
  qx_cli_http_body_function* on_body;
  void* body_context;
} qx_cli_http_reply_reader;

typedef struct qx_cli_http_request {
  const char* method;
  const char* path;
  const char* authority;
  const char* token_or_empty;
  const char* body_or_null;
  size_t body_length;
} qx_cli_http_request;

void qx_cli_http_reply_reader_begin(qx_cli_http_reply_reader* reader,
                                    qx_cli_http_body_function* on_body,
                                    void* body_context);

qx_cli_http_progress qx_cli_http_reply_reader_feed(
  qx_cli_http_reply_reader* reader, const uint8_t* bytes, size_t length,
  size_t* used_bytes, ft_err* error);

qx_cli_http_progress qx_cli_http_reply_reader_peer_closed(
  qx_cli_http_reply_reader* reader, ft_err* error);

bool qx_cli_http_is_head_read(const qx_cli_http_reply_reader* reader);

int32_t qx_cli_http_format_request(const qx_cli_http_request* request,
                                   char* out, size_t capacity);

#endif
