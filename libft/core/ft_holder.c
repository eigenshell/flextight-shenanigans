/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_holder.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NO_BARCODE 0

static const ft_holder HOLDERS[] = {
  {
    .type_id = "24x217",
    .crop_along_max_mm = 231.0,
    .crop_across_max_mm = 32.0,
    .fallback_grid_first_frame_mm = 2.02,
    .fallback_grid_pitch_mm = 38.02,
    .fallback_grid_frame_length_mm = 40.0,
    .fallback_grid_frame_count = 6,
    .page_description = "Filmchrome 24x36x6 (25.2 x 226.8 mm), "
                        "6 frames 35 mm with borders",
    .barcode_or_0 = 0x770C,
    .classify_band_across_start_mm = 5.5,
    .classify_band_across_end_mm = 25.5,
    .image_zone_across_start_mm = 1.5,
    .image_zone_across_end_mm = 29.5,
  },
};

#define HOLDER_COUNT (sizeof HOLDERS / sizeof HOLDERS[0])

const ft_holder* ft_get_holder_at(uint32_t index) {
  if(index >= HOLDER_COUNT) return NULL;
  return &HOLDERS[index];
}

const ft_holder* ft_find_holder_by_code(uint16_t code) {
  if(code == NO_BARCODE) return NULL;
  for(uint32_t index = 0; index < HOLDER_COUNT; index++) {
    if(HOLDERS[index].barcode_or_0 == code) return &HOLDERS[index];
  }
  return NULL;
}

const ft_holder* ft_find_holder(const char* name) {
  if(name == NULL) return NULL;
  for(uint32_t index = 0; index < HOLDER_COUNT; index++) {
    if(strcmp(HOLDERS[index].type_id, name) == 0) return &HOLDERS[index];
  }
  return NULL;
}
