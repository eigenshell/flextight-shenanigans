/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_LOG_JSON_H
#define QX_LOG_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_out.h"

#define QX_LOG_OUTPUT_LIMIT_BYTES ((size_t)32 * 1024 * 1024)
#define QX_LOG_TOO_MUCH_MESSAGE "this log holds too much to read"

typedef struct qx_log_text {
  const uint8_t* bytes;
  size_t length;
} qx_log_text;

typedef struct qx_log_id {
  uint64_t block;
  uint64_t line;
} qx_log_id;

bool qx_log_is_utf8(qx_log_text text);

int32_t qx_log_append_text_body(qx_out* out, qx_log_text text, ft_err* error);

int32_t qx_log_append_text(qx_out* out, qx_log_text text, ft_err* error);

int32_t qx_log_append_id(qx_out* out, qx_log_id id, ft_err* error);

#endif
