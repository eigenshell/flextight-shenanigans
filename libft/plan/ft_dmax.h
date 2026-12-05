/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_DMAX_H
#define FT_DMAX_H

#include <stdbool.h>

#include "ft_dmax_cal.h"
#include "ft_focus.h"

typedef struct ft_optics_limits {
  double min_optical_scale_ppi;
  double max_optical_scale_ppi;
  const ft_lens* lens;
  const ft_dmax_table* measurements;
} ft_optics_limits;

const ft_dmax_measure* ft_find_nearest_dmax_measure(
  const ft_dmax_table* oldest_first_with_rows, double scale_ppi);

bool ft_estimate_dmax(const ft_optics_limits* limits, double ppi,
                      double* red_dmax,
                      const ft_dmax_measure** measurement_used_or_null);

#endif
