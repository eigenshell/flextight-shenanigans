/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_DNG_H
#define SC_DNG_H

/* The archive's DNG (output spec 3, 8): uncompressed little-endian
 * LinearRaw RGB 16-bit, DNG 1.4, libft's tag set (ft_tiff_ifd.c) with
 * Orientation 5 (stored rows are scan lines; shown turned as ftdev's),
 * strips of about 256 KB. Every size is known before the first row, so
 * the header is written first and the rows follow, never patched. The
 * header is a generator: a fixed part of at most SC_DNG_FIXED_MAX bytes
 * held here, the StripOffsets and StripByteCounts arrays computed on
 * read (no heap, no buffer of their size). */

#include <stdbool.h>
#include <stdint.h>

#include "sc_queue.h"

#define SC_DNG_FIXED_MAX 2048
/* ImageDescription at its longest, NUL included */
#define SC_DNG_DESCRIPTION_MAX 512
/* bytes per pixel: 3 x 16 bits */
#define SC_DNG_PIXEL_BYTES 6

typedef struct sc_dng_info {
  /* pixels per row (the window's pixels), rows (aligned lines) */
  uint32_t width, height;
  /* XResolution / YResolution */
  uint32_t ppi;
  /* ImageDescription ("": none) and DateTime ("YYYY:MM:DD HH:MM:SS" or "") */
  const char* description;
  const char* date_time;
} sc_dng_info;

typedef struct sc_dng {
  uint8_t fixed[SC_DNG_FIXED_MAX];
  /* bytes of fixed used: where the strip arrays start */
  uint32_t fixed_length;
  uint32_t row_bytes, rows_per_strip, strip_count, height;
  /* the arrays (strip_count > 1) and the first row */
  uint32_t offsets_at, counts_at, data_at;
} sc_dng;

/* Lays out the header. 0, or -1 with reason (empty, over 4 GB, a
 * description too long). */
int32_t sc_dng_init(sc_dng* dng, const sc_dng_info* info,
                    char reason[SC_REASON_MAX]);

/* The header's bytes (the first row starts there). */
uint32_t sc_dng_header_length(const sc_dng* dng);

/* The whole file's bytes. */
uint64_t sc_dng_total_length(const sc_dng* dng);

/* Header bytes [offset, offset + length) into out (within the header). */
void sc_dng_read_header(const sc_dng* dng, uint64_t offset, uint8_t* out,
                        uint32_t length);

/* One row (u16 x width x 3, host order) as file bytes [offset, offset +
 * length) of that row into out. */
void sc_dng_read_row(const uint16_t* row, uint64_t offset, uint8_t* out,
                     uint32_t length);

#endif
