/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_exposure.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_format.h"
#include "ft_geom.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_text.h"
#include "ft_white_check.h"

#define UM_PER_MM 1000.0
#define CHANNELS 3
#define SHORTEST_SLOWED_EXPOSURE_X100 (FT_EXPOSURE_STOCK_X100 + 1)
#define PPI_WHOSE_WHITE_IS_KEPT 3460
#define CLIP_SHARE_USED_FOR_LAMP_DRIFT 0.97
#define CLIP_SHARE_WHERE_A_ROW_IS_UNCLIPPED 0.9
#define SAME_WHITE_TOLERANCE 0.02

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

static bool is_inside_a_utf8_character(char byte) {
  return ((unsigned char)byte & 0xC0) == 0x80;
}

static const char* get_end_of_name_that_fits(const char* strip) {
  size_t length = strlen(strip);
  if(length < FT_DMAX_STRIP_TEXT_BYTES) return strip;
  const char* end = strip + length - (FT_DMAX_STRIP_TEXT_BYTES - 1);
  while(is_inside_a_utf8_character(*end)) end++;
  return ft_skip_spaces(end);
}

uint32_t qx_shorten_until_the_white_fits(uint32_t exposure_x100,
                                         uint32_t window_ppi,
                                         const ft_lens* lens,
                                         const ft_clipping_white* white,
                                         const char* strip) {
  bool is_learned_on_this_strip =
    strcmp(white->learned_on_strip, get_end_of_name_that_fits(strip)) == 0;
  double kept_dn =
    is_learned_on_this_strip ? white->dn_or_0_for_that_strip : white->dn_or_0;
  if(kept_dn <= 0 || exposure_x100 <= SHORTEST_SLOWED_EXPOSURE_X100)
    return exposure_x100;
  double window_dn = kept_dn *
                     ft_estimate_relative_light(lens, window_ppi) /
                     ft_estimate_relative_light(lens, PPI_WHOSE_WHITE_IS_KEPT);
  double longest_x100 = CLIP_SHARE_USED_FOR_LAMP_DRIFT *
                        FT_WHITE_CLIPPED_FROM_MEAN_DN *
                        FT_EXPOSURE_STOCK_X100 /
                        window_dn;
  if(longest_x100 >= exposure_x100) return exposure_x100;
  if(longest_x100 <= SHORTEST_SLOWED_EXPOSURE_X100)
    return SHORTEST_SLOWED_EXPOSURE_X100;
  return (uint32_t)longest_x100;
}

static const ft_dmax_measure* find_newest_unclipped_row_or_null(
  const ft_dmax_table* table) {
  for(uint32_t index = table->count; index > 0; index--) {
    const ft_dmax_measure* row = &table->rows[index - 1];
    bool is_unclipped = true;
    for(uint32_t channel = 0; channel < CHANNELS; channel++) {
      if(row->mean_dark_dn[channel] + row->mean_white_minus_dark_dn[channel] >
         CLIP_SHARE_WHERE_A_ROW_IS_UNCLIPPED * FT_WHITE_CLIPPED_FROM_MEAN_DN)
        is_unclipped = false;
    }
    if(is_unclipped) return row;
  }
  return NULL;
}

static double rebuild_clipped_white_dn(const qx_slowed_white* slowed,
                                       const ft_dmax_table* table) {
  double brightest_dn = FT_WHITE_CLIPPED_FROM_MEAN_DN;
  const ft_dmax_measure* row = find_newest_unclipped_row_or_null(table);
  if(row == NULL) return brightest_dn;
  const double* row_span = row->mean_white_minus_dark_dn;
  uint32_t dimmest = 0;
  for(uint32_t channel = 1; channel < CHANNELS; channel++) {
    if(row_span[channel] < row_span[dimmest]) dimmest = channel;
  }
  double dimmest_span_dn = slowed->brightest_dn[dimmest] -
                           row->mean_dark_dn[dimmest] * slowed->line_stretch;
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    double dn = row->mean_dark_dn[channel] * slowed->line_stretch +
                dimmest_span_dn * row_span[channel] / row_span[dimmest];
    if(dn > brightest_dn) brightest_dn = dn;
  }
  return brightest_dn;
}

bool qx_learn_clipping_white(ft_dmax_table* table, const ft_lens* lens,
                             const qx_slowed_white* slowed) {
  ft_clipping_white* white = &table->clipping_white;
  double dn = 0;
  for(uint32_t channel = 0; channel < CHANNELS; channel++) {
    if(slowed->brightest_dn[channel] > dn) dn = slowed->brightest_dn[channel];
  }
  bool is_clipped = dn >= FT_WHITE_CLIPPED_FROM_MEAN_DN;
  if(is_clipped == false && white->dn_or_0 <= 0) return false;
  if(is_clipped) dn = rebuild_clipped_white_dn(slowed, table);
  dn *= ft_estimate_relative_light(lens, PPI_WHOSE_WHITE_IS_KEPT) /
        ft_estimate_relative_light(lens, slowed->window_ppi) /
        slowed->line_stretch;
  double dn_at_full_exposure =
    dn *
    get_exposure_whose_white_stays_unclipped(PPI_WHOSE_WHITE_IS_KEPT) /
    FT_EXPOSURE_STOCK_X100;
  if(is_clipped == false && dn_at_full_exposure < FT_WHITE_CLIPPED_FROM_MEAN_DN)
    dn = 0;
  if(fabs(dn - white->dn_or_0) <= SAME_WHITE_TOLERANCE * white->dn_or_0)
    return false;
  const char* strip = get_end_of_name_that_fits(slowed->strip);
  if(strcmp(white->learned_on_strip, strip) != 0) {
    white->dn_or_0_for_that_strip = white->dn_or_0;
    ft_format(white->learned_on_strip, sizeof white->learned_on_strip, "%s",
              strip);
  }
  white->dn_or_0 = dn;
  return true;
}
