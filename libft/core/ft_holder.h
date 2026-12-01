/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_HOLDER_H
#define FT_HOLDER_H

#include <stdint.h>

typedef struct ft_holder {
  const char* type_id;
  double crop_along_max_mm;
  double crop_across_max_mm;

  double fallback_grid_first_frame_mm;
  double fallback_grid_pitch_mm;
  double fallback_grid_frame_length_mm;
  uint32_t fallback_grid_frame_count;

  const char* page_description;
  uint16_t barcode_or_0;

  double classify_band_across_start_mm;
  double classify_band_across_end_mm;
  double image_zone_across_start_mm;
  double image_zone_across_end_mm;
} ft_holder;

const ft_holder* ft_find_holder(const char* name);

const ft_holder* ft_find_holder_by_code(uint16_t code);

const ft_holder* ft_get_holder_at(uint32_t index);

#endif
