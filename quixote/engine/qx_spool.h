/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_SPOOL_H
#define QX_SPOOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QX_SPOOL_RECORD_TYPE_END 5
#define QX_SPOOL_RECORD_HEAD_BYTES 9
#define QX_SPOOL_HEAD_TYPE_OFFSET 0
#define QX_SPOOL_HEAD_INDEX_OFFSET 1
#define QX_SPOOL_HEAD_LENGTH_OFFSET 5

bool qx_spool_ends_whole(const uint8_t* spool_tail, size_t tail_length);

#endif
