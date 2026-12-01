/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_QUEUE_H
#define QX_QUEUE_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_QUEUE_UNDO_MAX_ENTRIES 50
#define QX_QUEUE_UNDO_MAX_JOB_TEXT_BYTES (192 * 1024)

char* qx_queue(const char* call_name, const char* page_json,
               size_t page_json_bytes, ft_err* error);

uint32_t qx_queue_hash_label(const char* label_utf8, size_t label_bytes);

#endif
