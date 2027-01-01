/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_preview.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_geom.h"

#define MM_PER_INCH 25.4
#define STANDARD_PPI 525.0
#define STANDARD_BIN 12
#define STANDARD_SCALE_PPI 6300

static const ft_preview MODES[] = {
  {.name = "standard",
   .ppi_along_and_across = 525.0,
   .bin = 12,
   .detection_box_factor = 1},
  {.name = "o3150",
   .ppi_along_and_across = 525.0,
   .bin = 6,
   .detection_box_factor = 1},
  {.name = "1000",
   .ppi_along_and_across = 1000.0,
   .bin = 6,
   .detection_box_factor = 2},
  {.name = "1500",
   .ppi_along_and_across = 1500.0,
   .bin = 4,
   .detection_box_factor = 3},
};
#define MODE_COUNT (sizeof MODES / sizeof MODES[0])

const ft_preview* ft_find_preview(const char* name_or_null) {
  if(name_or_null == NULL) return NULL;
  if(strcmp(name_or_null, "525") == 0) return &MODES[0];
  for(size_t index = 0; index < MODE_COUNT; index++) {
    if(strcmp(MODES[index].name, name_or_null) == 0) return &MODES[index];
  }
  return NULL;
}

int64_t ft_get_holder_end_lines(const ft_holder* holder,
                                uint32_t resolution_field_ppi_x10000) {
  double ppi =
    resolution_field_ppi_x10000 / (double)FT_RESOLUTION_FIELD_PER_PPI;
  return (int64_t)floor(holder->end_mm / MM_PER_INCH * ppi + 1e-9);
}

int32_t ft_get_preview_rgb_row_offset_lines(const ft_preview* preview) {
  return FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / preview->bin;
}

void ft_get_preview_axes(const ft_preview* preview,
                         const ft_holder* holder_or_null_for_offset_0,
                         int64_t first_output_pixel, int32_t ccd_centre_pixel,
                         ft_axes* detection_axes) {
  int32_t factor = preview->detection_box_factor;
  double scale_ppi = preview->ppi_along_and_across * preview->bin;
  double detection_pixel_centre_ccd_pixels = (factor * preview->bin - 1) / 2.0;
  detection_axes->mm_per_line =
    MM_PER_INCH / preview->ppi_along_and_across * factor;
  int32_t whole_detection_lines_lost_to_alignment =
    ft_get_preview_rgb_row_offset_lines(preview) / factor;
  detection_axes->line_0_centre_along_mm =
    whole_detection_lines_lost_to_alignment * detection_axes->mm_per_line;
  double first_ccd_pixel =
    ft_get_ccd_pixel_from_output(first_output_pixel, 0, preview->bin) +
    detection_pixel_centre_ccd_pixels;
  double next_ccd_pixel =
    ft_get_ccd_pixel_from_output(first_output_pixel, factor, preview->bin) +
    detection_pixel_centre_ccd_pixels;
  double across_offset_mm =
    holder_or_null_for_offset_0 != NULL
      ? ft_get_holder_across_offset_mm(holder_or_null_for_offset_0)
      : 0;
  double first_drum_mm = ft_get_across_mm_from_ccd_pixel(
    first_ccd_pixel, scale_ppi, ccd_centre_pixel);
  detection_axes->pixel_0_centre_across_mm = first_drum_mm - across_offset_mm;
  detection_axes->mm_per_pixel =
    ft_get_across_mm_from_ccd_pixel(next_ccd_pixel, scale_ppi,
                                    ccd_centre_pixel) -
    first_drum_mm;
}

int32_t ft_build_holder_preview_descriptor(
  const uint8_t* flexcolor_525_window_template, const ft_lens* lens,
  const ft_holder* holder, uint8_t* descriptor_untouched_on_failure,
  int64_t* unchecked_ccd_steps, int64_t* unchecked_lens_steps) {
  uint8_t* descriptor = descriptor_untouched_on_failure;
  int64_t ccd;
  int64_t lens_position;
  if(ft_find_optics_positions(lens, holder->ppi * STANDARD_BIN, &ccd,
                              &lens_position) != 0) {
    return -1;
  }
  uint32_t resolution =
    (uint32_t)(holder->ppi * FT_RESOLUTION_FIELD_PER_PPI + 0.5);
  int64_t lines = ft_get_holder_end_lines(holder, resolution);
  if(ccd < 0 ||
     ccd > UINT32_MAX ||
     lens_position < 0 ||
     lens_position > UINT32_MAX ||
     lines <= 0 ||
     lines > UINT32_MAX) {
    return -1;
  }
  memcpy(descriptor, flexcolor_525_window_template,
         FT_SET_WINDOW_DESCRIPTOR_BYTES);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_RESOLUTION_BE32_OFFSET,
                        resolution);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_LINES_BE32_OFFSET,
                        (uint32_t)lines);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_CCD_BE32_OFFSET,
                        (uint32_t)ccd);
  ft_write_big_endian32(descriptor, FT_SET_WINDOW_LENS_BE32_OFFSET,
                        (uint32_t)lens_position);
  *unchecked_ccd_steps = ccd;
  *unchecked_lens_steps = lens_position;
  return 0;
}
