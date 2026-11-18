/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Baseline JPEG encoder. Pure (heap, no files), so it runs in the
 * browser: ft_encode_jpeg writes into memory; ft_write_jpeg
 * (ft_jpeg_io.c) puts that in a file. The bytes are what libjpeg-turbo
 * writes with the same settings (test_jpeg_ref pins it), so Quixote and
 * ftdev make identical JPEGs without libft linking libjpeg. */
#ifndef FT_JPEG_H
#define FT_JPEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* the quality our exports use */
#define FT_JPEG_QUALITY 90
/* the longest comment one COM marker holds */
#define FT_JPEG_COMMENT_MAX_BYTES 65533

/* Encode an image as a baseline JPEG: 4:4:4 (no chroma subsampling, so
 * film grain and fine colour survive), optimised Huffman tables.
 *
 * pixels              height rows of width pixels, 3 bytes each (encoded,
 *                     ft_quantise_output8)
 * quality             1..100: the IJG tables scaled as jpeg_set_quality
 *                     does, baseline
 * ppi                 the JFIF density in dots per inch; 0 = none
 * icc_profile         an ICC profile for APP2, icc_profile_length bytes;
 *                     NULL = none
 * comment             text for a COM marker (ftdev export puts the
 *                     resolved recipe there); NULL or "" = none, at most
 *                     FT_JPEG_COMMENT_MAX_BYTES
 * jpeg, jpeg_length   receive the JPEG in a malloc'd buffer; the caller
 *                     frees it
 *
 * Returns 0, or -1 with error filled (*jpeg NULL, *jpeg_length 0) on bad
 * arguments or no memory. */
int32_t ft_encode_jpeg(const uint8_t* pixels, uint32_t width, uint32_t height,
                       int32_t quality, double ppi, const uint8_t* icc_profile,
                       size_t icc_profile_length, const char* comment,
                       uint8_t** jpeg, size_t* jpeg_length, ft_err* error);

/* What ft_encode_jpeg_with and a stream write. ft_init_jpeg_settings:
 * FT_JPEG_QUALITY, the rest none (0, NULL, false).
 *
 * quality, ppi, icc_profile(_length), comment   as ft_encode_jpeg
 * orientation          the EXIF Orientation (TIFF tag 274) the viewer
 *                      applies, 1..8, in an APP1 after the JFIF APP0;
 *                      0 = no EXIF
 * is_standard_huffman  the T.81 Annex K.3 tables (libjpeg without
 *                      optimize_coding) instead of optimal ones: no
 *                      first pass, so a stream can write them first */
typedef struct ft_jpeg_settings {
  int32_t quality;
  double ppi;
  const uint8_t* icc_profile;
  size_t icc_profile_length;
  const char* comment;
  uint32_t orientation;
  bool is_standard_huffman;
} ft_jpeg_settings;

void ft_init_jpeg_settings(ft_jpeg_settings* settings);

/* ft_encode_jpeg with settings (ft_encode_jpeg is this with orientation
 * 0 and optimal tables). Returns 0, or -1 as ft_encode_jpeg. */
int32_t ft_encode_jpeg_with(const uint8_t* pixels, uint32_t width,
                            uint32_t height, const ft_jpeg_settings* settings,
                            uint8_t** jpeg, size_t* jpeg_length, ft_err* error);

/* A JPEG written while its rows arrive: the same bytes as
 * ft_encode_jpeg_with on the whole image (is_standard_huffman required),
 * in pieces. The height is fixed at the start (SOF0 comes first).
 * Memory: one block row (8 rows x width x 3 bytes) and a 4 KiB output
 * buffer, allocated once; nothing grows with the image.
 *
 * sink  takes each piece of the JPEG, in order (context passed back);
 *       returns 0, or non-zero to fail the stream
 *
 * ft_begin_jpeg_stream: the checks of ft_encode_jpeg_with, then the
 * headers (SOI ... SOS) to the sink. ft_push_jpeg_rows: any number of
 * rows (row_count x width x 3 bytes); every block row they complete is
 * encoded and sent. ft_end_jpeg_stream: after the height's last row: the
 * last block row (its missing rows repeat the last, as the whole image
 * does) and EOI. Each returns 0, or -1 with error filled (too many rows,
 * too few at the end, the sink failed; the stream is then over).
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

/* The same as ft_encode_jpeg, into the file path (removed again on
 * failure). Returns 0, or -1 with error filled. */
int32_t ft_write_jpeg(const char* path, const uint8_t* pixels, uint32_t width,
                      uint32_t height, int32_t quality, double ppi,
                      const uint8_t* icc_profile, size_t icc_profile_length,
                      const char* comment, ft_err* error);

#endif
