/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_exposure.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_geom.h"
#include "ft_line_period.h"
#include "ft_plan.h"

#define UM_PER_MM 1000.0

int64_t qx_get_window_ppi(const ft_crop_request* request) {
  if(request->bin_or_0_fastest < 1) return 0;
  int64_t ppi = lround(request->ppi);
  int64_t ppi_max = (int64_t)(FT_SCALE_MAX_PPI / request->bin_or_0_fastest);
  return ppi > ppi_max ? ppi_max : ppi;
}

uint32_t qx_get_window_pixels_per_line(const ft_crop_request* request) {
  int64_t width_um = (int32_t)lround(request->w_mm * UM_PER_MM);
  return (uint32_t)ft_get_window_pixels_from_um(width_um,
                                                qx_get_window_ppi(request));
}

typedef struct exposure_from_ppi {
  uint32_t window_ppi_min;
  uint32_t exposure_x100;
} exposure_from_ppi;

static const exposure_from_ppi WHITE_STAYS_UNCLIPPED_HIGHEST_PPI_FIRST[] = {
  {3460, 170}, {3000, 145}, {2450, 120}, {0, FT_EXPOSURE_STOCK_X100}};

static uint32_t get_exposure_whose_white_stays_unclipped(uint32_t window_ppi) {
  const exposure_from_ppi* step = WHITE_STAYS_UNCLIPPED_HIGHEST_PPI_FIRST;
  while(window_ppi < step->window_ppi_min) step++;
  return step->exposure_x100;
}

uint32_t qx_get_window_exposure_x100(const ft_crop_request* request,
                                     bool prefers_speed_over_dmax) {
  if(prefers_speed_over_dmax) return FT_EXPOSURE_STOCK_X100;
  uint32_t window_ppi = (uint32_t)qx_get_window_ppi(request);
  ft_line_period_setting setting = {(uint32_t)request->bin_or_0_fastest,
                                    qx_get_window_pixels_per_line(request)};
  uint32_t drum_reach = ft_find_exposure_reach_x100(window_ppi, setting);
  uint32_t exposure = get_exposure_whose_white_stays_unclipped(window_ppi);
  return exposure < drum_reach ? exposure : drum_reach;
}
