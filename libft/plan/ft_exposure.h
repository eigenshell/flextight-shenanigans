/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_EXPOSURE_H
#define FT_EXPOSURE_H

#include <stdint.h>

#include "ft.h"
#include "ft_dmax.h"
#include "ft_plan.h"

#define FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100 150
#define FT_EXPOSURE_PREVIEW_PIXELS_POOLED_PER_SIDE 4
#define FT_EXPOSURE_SNR_WANTED 10.0
#define FT_EXPOSURE_SHARE_OF_FRAME_WORTH_IT 0.02
#define FT_EXPOSURE_ADC_SHARE_KEPT_FOR_DARK_GROWTH 0.1

typedef struct ft_preview_frame {
  const float* rgb_transmittance;
  uint32_t pixels_per_line;
  uint32_t lines;
  uint32_t x, y, width, height;
} ft_preview_frame;

typedef struct ft_exposure_advice {
  double floor_density[3];
  double share_below_wanted_snr[3];
  double thinnest_transmittance[3];
  uint32_t clip_safe_exposure_x100;
  uint32_t exposure_x100;
} ft_exposure_advice;

int32_t ft_advise_exposure(const ft_preview_frame* frame,
                           const ft_dmax_table* measurements,
                           const ft_lens* lens, double planned_scale_ppi,
                           ft_exposure_advice* advice, ft_err* error);

#endif
