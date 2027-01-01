/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PREVIEW_H
#define FT_PREVIEW_H

#include <stdint.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"

#define FT_PREVIEW_LINES_AT_525 4795L
#define FT_RESOLUTION_FIELD_PER_PPI 10000
#define FT_PREVIEW_FIRST_PIXEL 2
#define FT_PREVIEW_PIXEL_COUNT 666

typedef struct ft_preview {
  const char* name;
  double ppi_along_and_across;
  int32_t bin;
  int32_t detection_box_factor;
} ft_preview;

const ft_preview* ft_find_preview(const char* name_or_null);

int64_t ft_get_holder_end_lines(const ft_holder* holder,
                                uint32_t resolution_field_ppi_x10000);

int32_t ft_get_preview_rgb_row_offset_lines(const ft_preview* preview);

void ft_get_preview_axes(const ft_preview* preview,
                         const ft_holder* holder_or_null_for_offset_0,
                         int64_t first_output_pixel, int32_t ccd_centre_pixel,
                         ft_axes* detection_axes);

#define FT_SET_WINDOW_DESCRIPTOR_BYTES 84
#define FT_SET_WINDOW_RESOLUTION_BE32_OFFSET 10
#define FT_SET_WINDOW_FIRST_PIXEL_BE32_OFFSET 14
#define FT_SET_WINDOW_PIXELS_BE32_OFFSET 22
#define FT_SET_WINDOW_CCD_BE32_OFFSET 56
#define FT_SET_WINDOW_LENS_BE32_OFFSET 60
#define FT_SET_WINDOW_LINES_BE32_OFFSET 26
#define FT_SET_WINDOW_DRUM_BE32_OFFSET 64

int32_t ft_build_holder_preview_descriptor(
  const uint8_t* flexcolor_525_window_template, const ft_lens* lens,
  const ft_holder* holder, uint8_t* descriptor_untouched_on_failure,
  int64_t* unchecked_ccd_steps, int64_t* unchecked_lens_steps);

#endif
