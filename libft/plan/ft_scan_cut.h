/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SCAN_CUT_H
#define FT_SCAN_CUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_job.h"
#include "ft_scan_plan.h"

typedef struct ft_scan_metadata {
  double ppi;
  int32_t bin;
  int32_t pixels_per_line;
  int32_t ccd_centre_pixel_or_0_not_recorded;
  int64_t first_output_pixel_across;
  int64_t first_line_along;
  int64_t planned_lines_or_0;
  ft_film film;
  char holder[FT_HOLDER_ID_MAX];
  double target_long_side_pixels;
  bool every_frame_at_strip_ppi;
  bool has_film_base;
  double film_base_density[3];
  uint32_t frame_count;
  ft_scan_frame preview_frames[FT_MAX_FRAMES_PER_STRIP];
} ft_scan_metadata;

int32_t ft_parse_scan_metadata(const char* text, size_t text_length,
                               ft_scan_metadata* metadata, ft_err* error);

typedef enum ft_frame_box_index {
  FT_FRAME_BOX_FIRST_ALIGNED_ROW,
  FT_FRAME_BOX_FIRST_COLUMN,
  FT_FRAME_BOX_ROWS,
  FT_FRAME_BOX_COLUMNS,
  FT_FRAME_BOX_COUNT
} ft_frame_box_index;

int32_t ft_locate_scan_frame(const ft_scan_metadata* metadata, uint32_t index,
                             int32_t ccd_centre_pixel_if_not_recorded,
                             int64_t box[FT_FRAME_BOX_COUNT], ft_err* error);

int32_t ft_format_scan_metadata(char* text_or_null, size_t capacity,
                                const ft_job* job, int32_t scan_or_0,
                                const int32_t* frame_numbers_without_scan,
                                int32_t frame_number_count,
                                double target_long_side_pixels);

#endif
