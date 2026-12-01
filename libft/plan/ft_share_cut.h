/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SHARE_CUT_H
#define FT_SHARE_CUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_job.h"
#include "ft_share.h"

typedef struct ft_share_metadata {
  double ppi;
  int32_t bin;
  int32_t pixels_per_line;
  int64_t first_output_pixel_across;
  int64_t first_line_along;
  int64_t planned_lines_or_0;
  ft_film film;
  char holder[16];
  double share_pixels;
  bool half_frames_at_full_frame_ppi;
  bool has_film_base;
  double film_base_density[3];
  uint32_t frame_count;
  ft_share_frame preview_frames[FT_MAX_FRAMES_PER_STRIP];
} ft_share_metadata;

int32_t ft_parse_share_metadata(const char* text, size_t text_length,
                                ft_share_metadata* metadata, ft_err* error);

typedef enum ft_share_box_index {
  FT_SHARE_BOX_FIRST_ALIGNED_ROW,
  FT_SHARE_BOX_FIRST_COLUMN,
  FT_SHARE_BOX_ROWS,
  FT_SHARE_BOX_COLUMNS,
  FT_SHARE_BOX_COUNT
} ft_share_box_index;

int32_t ft_locate_share_frame(const ft_share_metadata* metadata, uint32_t index,
                              int64_t box[FT_SHARE_BOX_COUNT], ft_err* error);

int32_t ft_format_share_metadata(char* text_or_null, size_t capacity,
                                 const ft_job* job, int32_t group_or_0,
                                 const int32_t* frame_numbers_without_group,
                                 int32_t frame_number_count,
                                 double share_pixels);

#endif
