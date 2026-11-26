/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Baseline JPEG encoder, written while the rows arrive. Pure (heap, no
 * files), so it runs in the browser. The bytes are what libjpeg-turbo
 * writes with the same settings (test_jpeg_ref pins it), without libft
 * linking libjpeg. */
#ifndef FT_JPEG_H
#define FT_JPEG_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* the quality our exports use */
#define FT_JPEG_QUALITY 90
/* the longest comment one COM marker holds */
#define FT_JPEG_COMMENT_MAX_BYTES 65533

/* What a stream writes. ft_init_jpeg_settings: FT_JPEG_QUALITY, the rest
 * none (0, NULL).
 *
 * quality             1..100: the IJG tables scaled as jpeg_set_quality
 *                     does, baseline
 * ppi                 the JFIF density in dots per inch; 0 = none
 * icc_profile         an ICC profile for APP2, icc_profile_length bytes;
 *                     NULL = none
 * comment             text for a COM marker (the page puts the print
 *                     text there); NULL or "" = none, at most
 *                     FT_JPEG_COMMENT_MAX_BYTES
 * orientation         the EXIF Orientation (TIFF tag 274) the viewer
 *                     applies, 1..8, in an APP1 after the JFIF APP0;
 *                     0 = no EXIF */
typedef struct ft_jpeg_settings {
  int32_t quality;
  double ppi;
  const uint8_t* icc_profile;
  size_t icc_profile_length;
  const char* comment;
  uint32_t orientation;
} ft_jpeg_settings;

void ft_init_jpeg_settings(ft_jpeg_settings* settings);

/* A JPEG written while its rows arrive: 4:4:4 (no chroma subsampling,
 * so film grain and fine colour survive), the standard Huffman tables
 * (T.81 Annex K.3: no first pass), in pieces. The height is fixed at the
 * start (SOF0 comes first).
 * Memory: one block row (8 rows x width x 3 bytes) and a 4 KiB output
 * buffer, allocated once; nothing grows with the image.
 *
 * sink  takes each piece of the JPEG, in order (context passed back);
 *       returns 0, or non-zero to fail the stream
 *
 * ft_begin_jpeg_stream: the settings checked (size, quality, ICC
 * length, comment length, orientation), then the headers (SOI ... SOS)
 * to the sink. ft_push_jpeg_rows: any number of rows (row_count x width
 * x 3 bytes, encoded: ft_quantise_output8); every block row they complete
 * is encoded and sent. ft_end_jpeg_stream: after the height's last row:
 * the last block row (its missing rows repeat the last) and EOI. Each
 * returns 0, or -1 with error filled (too many rows, too few at the end,
 * the sink failed; the stream is then over).
 * ft_free_jpeg_stream: at any point, NULL allowed. */
typedef struct ft_jpeg_stream ft_jpeg_stream;
typedef int32_t (*ft_jpeg_sink)(void* context, const uint8_t* bytes,
                                size_t length);
int32_t ft_begin_jpeg_stream(uint32_t width, uint32_t height,
                             const ft_jpeg_settings* settings,
                             ft_jpeg_sink sink, void* context,
                             ft_jpeg_stream** stream, ft_err* error);
int32_t ft_push_jpeg_rows(ft_jpeg_stream* stream, const uint8_t* rows,
                          uint32_t row_count, ft_err* error);
int32_t ft_end_jpeg_stream(ft_jpeg_stream* stream, ft_err* error);
void ft_free_jpeg_stream(ft_jpeg_stream* stream);

#endif
