/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SHARPNESS_H
#define FT_SHARPNESS_H

#include <stdint.h>

#include "ft_geom.h"
#include "ft_job.h"

double ft_find_focus_band(const float* transmittance_rgb, int lines, int px,
                          const ft_axes* ax, const ft_job_frame* frame,
                          double* texture_score_out);

double ft_measure_sharpness(const float* image, uint32_t width,
                            uint32_t height);

#define FT_GRAIN_PAIRS_MIN 100
double ft_measure_grain_sharpness(const float* transmittance_rgb,
                                  uint32_t lines, uint32_t px,
                                  const float* dark_pair_variances,
                                  const float* white_pair_variances,
                                  const uint8_t* keep_mask_or_null);

#endif
