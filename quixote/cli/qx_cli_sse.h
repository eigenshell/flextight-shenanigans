/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_SSE_H
#define QX_CLI_SSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_CLI_SSE_LINE_BYTES_MAX (1024 * 1024)
#define QX_CLI_SSE_NAME_BYTES 64
#define QX_CLI_SSE_ID_BYTES 32

typedef struct qx_cli_sse_event {
  const char* id;
  const char* name;
  const char* data;
  size_t data_length;
} qx_cli_sse_event;

typedef int32_t qx_cli_sse_event_function(void* context,
                                          const qx_cli_sse_event* event,
                                          ft_err* error);

typedef struct qx_cli_sse_text {
  char* bytes;
  size_t length;
  size_t capacity;
} qx_cli_sse_text;

typedef struct qx_cli_sse_reader {
  qx_cli_sse_text line;
  qx_cli_sse_text data;
  bool has_data;
  bool was_carriage_return;
  char name[QX_CLI_SSE_NAME_BYTES];
  char last_id[QX_CLI_SSE_ID_BYTES];
  qx_cli_sse_event_function* on_event;
  void* event_context;
} qx_cli_sse_reader;

void qx_cli_sse_reader_begin(qx_cli_sse_reader* reader,
                             qx_cli_sse_event_function* on_event,
                             void* event_context);

int32_t qx_cli_sse_reader_feed(qx_cli_sse_reader* reader, const uint8_t* bytes,
                               size_t length, ft_err* error);

void qx_cli_sse_reader_end(qx_cli_sse_reader* reader);

#endif
