/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_dmax.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_plan.h"

/* Slack when comparing a scale with the limits, the same as
 * ft_find_bins_for_ppi uses: a scale of 1500.0000001 still counts as 1500. */
#define SCALE_TOLERANCE 1e-6

/* The bins the scanner can read with, smallest first: the smallest bin
 * gives the lowest scale, so the most light. */
static const uint32_t BINS[] = {1, 2, 3, 4, 6, 12};

/* The measurement nearest scale_ppi by ratio; of equally near ones the
 * newest (the table is oldest first). table has at least one row. */
static const ft_dmax_measure* find_nearest(const ft_dmax_table* table,
                                           double scale_ppi) {
  const ft_dmax_measure* nearest = NULL;
  double nearest_distance = 0;
  for(uint32_t index = 0; index < table->count; index++) {
    const ft_dmax_measure* row = &table->rows[index];
    double distance = fabs(log(row->scale_ppi / scale_ppi));
    if(nearest == NULL || distance <= nearest_distance + SCALE_TOLERANCE) {
      nearest = row;
      nearest_distance = distance;
    }
  }
  return nearest;
}

bool ft_estimate_dmax(const ft_optics_limits* limits, double ppi, double* dmax,
                      const ft_dmax_measure** source) {
  if(limits == NULL || limits->lens == NULL) return false;
  if(limits->measured == NULL || limits->measured->count == 0) return false;
  /* isfinite is false for NAN and INFINITY */
  if(isfinite(ppi) == false || ppi <= 0) return false;

  for(size_t index = 0; index < sizeof BINS / sizeof BINS[0]; index++) {
    double scale_ppi = ppi * BINS[index];
    bool is_too_low = scale_ppi < limits->min_scale_ppi - SCALE_TOLERANCE;
    bool is_too_high = scale_ppi > limits->max_scale_ppi + SCALE_TOLERANCE;
    if(is_too_low || is_too_high) continue;

    const ft_dmax_measure* row = find_nearest(limits->measured, scale_ppi);
    /* the light at scale_ppi relative to the measured scale */
    double light_ratio =
      ft_estimate_relative_light(limits->lens, scale_ppi) /
      ft_estimate_relative_light(limits->lens, row->scale_ppi);
    double span = row->span[0] * light_ratio;
    /* the white cannot go above the ADC's top */
    double span_limit = FT_RAW_MAX - row->dark[0];
    if(span > span_limit) span = span_limit;
    *dmax = log10(span / row->sigma[0]);
    if(source != NULL) *source = row;
    return true;
  }
  return false;
}
