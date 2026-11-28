/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DNG_STREAM_H
#define FT_DNG_STREAM_H

/* A DNG written as its rows come (one-scan-path spec rule 2; moved from
 * Sancho's sc_dng unchanged but for names, the failure type and the
 * Orientation): uncompressed little-endian LinearRaw RGB 16-bit, DNG
 * 1.4, with Orientation from the caller (5: stored rows are scan lines,
 * shown turned), strips of about 256 KB. Every size is known before the
 * first row, so the header is written first and the rows follow, never
 * patched. The header is a generator: a fixed part of at most
 * FT_DNG_STREAM_FIXED_MAX bytes held here, the StripOffsets and
 * StripByteCounts arrays computed on read (no heap, no buffer of their
 * size). The samples: ft_dng.h. */

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"

#define FT_DNG_STREAM_FIXED_MAX 2048
/* ImageDescription at its longest, NUL included */
#define FT_DNG_STREAM_DESCRIPTION_MAX 512
/* bytes per pixel: 3 x 16 bits */
#define FT_DNG_STREAM_PIXEL_BYTES 6
/* the Software tag: Sancho's archive DNG's own words, kept so the bytes
 * stay the same (plan decision U1) */
#define FT_DNG_STREAM_SOFTWARE "flextight-shenanigans sancho"
/* the Orientation of rows that are scan lines (lines across the film) */
#define FT_DNG_STREAM_SCAN_ORIENTATION 5

typedef struct ft_dng_stream_info {
  /* pixels per row, rows */
  uint32_t width, height;
  /* XResolution / YResolution */
  uint32_t ppi;
  /* ImageDescription ("": none) and DateTime ("YYYY:MM:DD HH:MM:SS" or "") */
  const char* description;
  const char* date_time;
  /* the TIFF Orientation, 1..8 (FT_DNG_STREAM_SCAN_ORIENTATION: rows as
   * scanned) */
  uint16_t orientation;
  /* NoiseProfile: S_r O_r S_g O_g S_b O_b, variance = S x + O over the
   * samples / 65535 (ft_noise_model.h's transmittance); NULL: none */
  const double* noise_profile;
} ft_dng_stream_info;

typedef struct ft_dng_stream {
  /* the header's fixed part: the IFD and its values */
  uint8_t fixed[FT_DNG_STREAM_FIXED_MAX];
  /* bytes of fixed used: where the strip arrays start */
  uint32_t fixed_length;
  /* bytes per row, rows per strip, strips, rows */
  uint32_t row_bytes, rows_per_strip, strip_count, height;
  /* the arrays (strip_count > 1) and the first row */
  uint32_t offsets_at, counts_at, data_at;
} ft_dng_stream;

/* Lays out the header. 0, or -1 with error filled (empty, over 4 GB, a
 * description too long, an orientation outside 1..8). */
int32_t ft_dng_stream_init(ft_dng_stream* dng, const ft_dng_stream_info* info,
                           ft_err* error);

/* The header's bytes (the first row starts there). */
uint32_t ft_dng_stream_header_length(const ft_dng_stream* dng);

/* Header bytes [offset, offset + length) into out (within the header). */
void ft_dng_stream_read_header(const ft_dng_stream* dng, uint64_t offset,
                               uint8_t* out, uint32_t length);

/* One row (u16 x width x 3, host order) as file bytes [offset, offset +
 * length) of that row into out. */
void ft_dng_stream_read_row(const uint16_t* row, uint64_t offset, uint8_t* out,
                            uint32_t length);

#endif
