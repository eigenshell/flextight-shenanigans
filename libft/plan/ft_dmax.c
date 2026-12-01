/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dmax.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_plan.h"

#define SCALE_TOLERANCE_PPI 1e-6

static const uint32_t BINS_MOST_LIGHT_FIRST[] = {1, 2, 3, 4, 6, 12};

static const ft_dmax_measure* find_nearest_by_ratio_newest_of_equals(
  const ft_dmax_table* oldest_first_with_rows, double scale_ppi) {
  const ft_dmax_table* table = oldest_first_with_rows;
  const ft_dmax_measure* nearest = NULL;
  double nearest_distance = 0;
  for(uint32_t index = 0; index < table->count; index++) {
    const ft_dmax_measure* row = &table->rows[index];
    double distance = fabs(log(row->optical_scale_ppi / scale_ppi));
    if(nearest == NULL || distance <= nearest_distance + SCALE_TOLERANCE_PPI) {
      nearest = row;
      nearest_distance = distance;
    }
  }
  return nearest;
}

bool ft_estimate_dmax(const ft_optics_limits* limits, double ppi,
                      double* red_dmax,
                      const ft_dmax_measure** measurement_used_or_null) {
  if(limits == NULL || limits->lens == NULL) return false;
  if(limits->measurements == NULL || limits->measurements->count == 0) {
    return false;
  }
  if(isfinite(ppi) == false || ppi <= 0) return false;

  for(size_t index = 0;
      index < sizeof BINS_MOST_LIGHT_FIRST / sizeof BINS_MOST_LIGHT_FIRST[0];
      index++) {
    double scale_ppi = ppi * BINS_MOST_LIGHT_FIRST[index];
    bool is_too_low =
      scale_ppi < limits->min_optical_scale_ppi - SCALE_TOLERANCE_PPI;
    bool is_too_high =
      scale_ppi > limits->max_optical_scale_ppi + SCALE_TOLERANCE_PPI;
    if(is_too_low || is_too_high) continue;

    const ft_dmax_measure* row =
      find_nearest_by_ratio_newest_of_equals(limits->measurements, scale_ppi);
    double light_relative_to_measured_scale =
      ft_estimate_relative_light(limits->lens, scale_ppi) /
      ft_estimate_relative_light(limits->lens, row->optical_scale_ppi);
    double span =
      row->mean_white_minus_dark_dn[0] * light_relative_to_measured_scale;
    double adc_top_above_dark = FT_ADC_RAW_MAX - row->mean_dark_dn[0];
    if(span > adc_top_above_dark) span = adc_top_above_dark;
    *red_dmax = log10(span / row->read_noise_sigma_dn[0]);
    if(measurement_used_or_null != NULL) *measurement_used_or_null = row;
    return true;
  }
  return false;
}
