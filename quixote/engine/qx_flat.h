/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FLAT_H
#define QX_FLAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_calib.h"
#include "ft_develop.h"

typedef struct qx_flat {
  int64_t pixels_per_line;
  int64_t first_pixel;
  int64_t bin;
  float* dark_line;
  float* white_line;
  ft_faulty_pixels faulty;
} qx_flat;

void qx_flat_read_meta(qx_flat* flat, const char* meta, size_t meta_length);

int32_t qx_flat_begin(qx_flat* flat, const uint16_t* calibration,
                      size_t calibration_lines, const char* faulty_text_or_null,
                      size_t faulty_text_length, ft_err* error_or_null);

int32_t qx_flat_flatten_lines(const qx_flat* flat, const uint16_t* raw,
                              size_t lines, float* transmittance_out);

int32_t qx_flat_add_defects(qx_flat* flat, const ft_defects* defects_or_null,
                            ft_err* error_or_null);

void qx_flat_free(qx_flat* flat);

bool qx_flat_has_noise_profile(const uint16_t* calibration,
                               size_t calibration_lines,
                               int64_t pixels_per_line,
                               double variance_slope_offset_rgb[6]);

#endif
