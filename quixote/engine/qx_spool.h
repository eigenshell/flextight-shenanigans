/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_spool: what the page reads from a task's spool file (stream.js's
 * strips/<strip>/<name>@<boot>.<id>.rec) without the socket's worker.
 * A record is [u8 type][u32 index][u32 length][bytes], little-endian.
 * Browser tier: no files (the page reads the bytes, this judges them). */
#ifndef QX_SPOOL_H
#define QX_SPOOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* a record's type: the END of a part (Sancho's data_socket.h) */
#define QX_SPOOL_END 5

/* The spool's last bytes (tail, length bytes: its last 128 or all of
 * it) -> whether the record that ends the file is an END of crop 0 (the
 * window, or the preview, scanned to its end: its text "crop=0 kept=N
 * wanted=M"). The first offset where a record of type END starts whose
 * length reaches exactly to the tail's end decides. */
bool qx_spool_ends_whole(const uint8_t* tail, size_t length);

#endif
