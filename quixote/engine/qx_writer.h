/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_WRITER_H
#define QX_WRITER_H

#include <stddef.h>

#include "ft.h"

#define QX_WRITER_FEED_CHUNK_BYTES (1 << 20)

char* qx_writer(const char* call_name, const char* writer_json,
                size_t writer_json_bytes, ft_err* error);

#endif
