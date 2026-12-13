/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_JPEG_H
#define FT_JPEG_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_jpeg_blocks.h"

#define FT_JPEG_EXPORT_QUALITY 95
#define FT_JPEG_COMMENT_MAX_BYTES 65533

typedef struct ft_jpeg_settings {
  int32_t quality;
  double ppi;
  const uint8_t* icc_profile;
  size_t icc_profile_length;
  const char* comment;
  uint32_t orientation;
} ft_jpeg_settings;

void ft_init_jpeg_settings(ft_jpeg_settings* settings);
void ft_build_jpeg_block_tables(int32_t quality, ft_jpeg_block_tables* tables);

typedef struct ft_jpeg_stream ft_jpeg_stream;
typedef int32_t (*ft_jpeg_sink)(void* context, const uint8_t* bytes,
                                size_t length);
int32_t ft_begin_jpeg_stream(uint32_t width, uint32_t height,
                             const ft_jpeg_settings* settings,
                             ft_jpeg_sink sink, void* context,
                             ft_jpeg_stream** stream, ft_err* error);
int32_t ft_push_jpeg_rows(ft_jpeg_stream* stream,
                          const uint8_t* rows_from_ft_quantise_output8,
                          uint32_t row_count, ft_err* error);
int32_t ft_push_jpeg_coefficients(
  ft_jpeg_stream* stream,
  const int16_t* natural_order_coefficients_as_ft_quantise_jpeg_blocks_writes,
  uint32_t block_rows_of_8_image_rows, ft_err* error);
const ft_jpeg_block_tables* ft_get_jpeg_block_tables_matching_the_headers(
  const ft_jpeg_stream* stream);
int32_t ft_end_jpeg_stream(ft_jpeg_stream* stream, ft_err* error);
void ft_free_jpeg_stream(ft_jpeg_stream* stream);

#endif
