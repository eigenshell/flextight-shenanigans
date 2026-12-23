/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FLATFIELD_H
#define FT_FLATFIELD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define FT_FLATFIELD_FAULTY_PIXELS_PER_CHANNEL_MAX 64
#define FT_FLATFIELD_WINDOW_PIXELS_MAX 10000
#define FT_FLATFIELD_CORE_BYTES_MAX \
  ((size_t)FT_FLATFIELD_WINDOW_PIXELS_MAX * (3 * 4 * 2 + 3 * 2))
#define FT_FLATFIELD_RING_BYTES_MAX \
  ((size_t)FT_FLATFIELD_WINDOW_PIXELS_MAX * 36 * 2)
#define FT_FLATFIELD_NO_NEIGHBOUR -1

typedef struct ft_flatfield_repair {
  int32_t output_pixel, left_good_pixel, right_good_pixel;
} ft_flatfield_repair;

typedef struct ft_flatfield {
  uint32_t pixels, bin, row_spacing_lines;
  int32_t window_first_pixel;
  uint32_t values_per_line;
  float *dark, *gain;
  uint16_t* corrected_line;
  uint16_t *blue_ring, *green_ring;
  bool is_ready;
  int32_t faulty_ccd_pixels[3][FT_FLATFIELD_FAULTY_PIXELS_PER_CHANNEL_MAX];
  uint32_t faulty_count[3];
  ft_flatfield_repair repairs[3][FT_FLATFIELD_FAULTY_PIXELS_PER_CHANNEL_MAX];
  uint32_t repair_count[3];
  uint64_t image_lines_corrected;
} ft_flatfield;

size_t ft_flatfield_core_bytes(uint32_t pixels, uint32_t bin);
size_t ft_flatfield_ring_bytes(uint32_t pixels, uint32_t bin);

int32_t ft_flatfield_init(ft_flatfield* flatfield, void* core_4_byte_aligned,
                          size_t core_bytes, void* ring_4_byte_aligned,
                          size_t ring_bytes, uint32_t pixels, uint32_t bin,
                          int32_t descriptor_first_pixel_at_byte_14,
                          ft_err* error);

uint32_t ft_flatfield_faulty_pixels(ft_flatfield* flatfield,
                                    const uint8_t* faul_pixs_text,
                                    uint32_t length_bytes);

int32_t ft_flatfield_calibrate(ft_flatfield* flatfield,
                               const uint16_t* calibration_raw, uint32_t lines,
                               ft_err* error);

int32_t ft_flatfield_image_line(ft_flatfield* flatfield,
                                const uint8_t* line_le16, uint32_t length_bytes,
                                ft_err* error);

#endif
