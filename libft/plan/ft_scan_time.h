/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SCAN_TIME_H
#define FT_SCAN_TIME_H

#include <stdint.h>

#include "ft.h"
#include "ft_holder.h"

typedef struct ft_frame_time_inputs {
  double output_ppi;
  uint32_t bin;
  double along_length_mm;
  uint32_t pixels_per_line;
  uint32_t exposure_x100;
  uint32_t focus_crop_count;
  const ft_holder* holder_or_null;
} ft_frame_time_inputs;

int32_t ft_estimate_frame_seconds(const ft_frame_time_inputs* inputs,
                                  double* seconds, ft_err* error);

#endif
