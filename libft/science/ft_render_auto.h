/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_RENDER_AUTO_H
#define FT_RENDER_AUTO_H

#include <stdint.h>

#include "ft_image.h"
#include "ft_render.h"

typedef enum ft_range_status {
  FT_RANGE_NOT_MEASURED,
  FT_RANGE_MEASURED,
  FT_RANGE_AT_FLOOR,
  FT_RANGE_AT_CEILING
} ft_range_status;

int32_t ft_estimate_base_from_frames(const ft_image* const* pooled_frames,
                                     uint32_t frame_count, ft_render_mode mode,
                                     float base_density_out[3], ft_err* error);

int32_t ft_estimate_recipe(const ft_image* const* pooled_frames,
                           uint32_t frame_count, ft_recipe* recipe,
                           ft_range_status range_status_out[3], ft_err* error);

float ft_estimate_auto_exposure(const ft_recipe* recipe);

#endif
