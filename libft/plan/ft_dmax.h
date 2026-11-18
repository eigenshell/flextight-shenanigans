/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Dmax for a scan at a given ppi, from this scanner's measurements.
 *
 * Dmax is the densest film the scan can still see through. It depends on
 * how much light reaches each sample: the lamp, and the optical scale
 * (ppi x bin) the scanner reads at. Each calibration burst measures it
 * at its own scale (ft_dmax_cal.h); a scan at another scale gets the
 * nearest measurement, its span carried over by the lens's light ratio
 * (ft_estimate_relative_light) and capped at the ADC's top. With no
 * measurement, or where no bin fits the optics limits, there is no
 * estimate, and never a fallback value. */
#ifndef FT_DMAX_H
#define FT_DMAX_H

#include <stdbool.h>

#include "ft_dmax_cal.h"
#include "ft_focus.h"

/* The optical scales the scanner can reach, and what it measured. The
 * caller passes them, because they can change (today FT_SCALE_MIN_PPI,
 * FT_SCALE_MAX_PPI and the scanner's focus.txt; the focus floor may
 * move). */
typedef struct ft_optics_limits {
  /* the lowest optical scale (ppi x bin) the optics can do */
  double min_scale_ppi;
  /* the highest optical scale (ppi x bin) the optics can do */
  double max_scale_ppi;
  /* the lens, for the light ratio between scales */
  const ft_lens* lens;
  /* this scanner's measurements; NULL or empty: no estimate */
  const ft_dmax_table* measured;
} ft_optics_limits;

/* Estimate the per-read Dmax (R) of a scan at ppi.
 *
 * Tries the bins 1, 2, 3, 4, 6 and 12, smallest first, and uses the
 * first one whose scale ppi x bin lies within limits (with the same
 * 1e-6 tolerance as ft_find_bins_for_ppi). The smallest scale gives the most
 * light, so the best Dmax. The measurement at the nearest scale (by
 * ratio; the newest of equals) gives it: its span x the light ratio
 * between the two scales, at most FT_RAW_MAX - its dark, over its sigma.
 *
 * limits  the optics limits and the measurements
 * ppi     the output resolution of the scan
 * dmax    receives the estimate
 * source  receives the measurement used; may be NULL
 *
 * Returns true and fills in *dmax (and *source) when a bin fits and
 * there is a measurement. Returns false and leaves both untouched when
 * no bin fits, when ppi is not a positive number, or when limits, its
 * lens or its measurements are NULL or empty. */
bool ft_estimate_dmax(const ft_optics_limits* limits, double ppi, double* dmax,
                      const ft_dmax_measure** source);

#endif
