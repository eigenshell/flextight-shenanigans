/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Small statistics helpers shared by the detectors and the planners: the
 * k-th smallest value (for medians and percentiles), qsort's comparison
 * for doubles, and clamping. Pure C99: no allocation, no stdio, so they
 * also run in the browser (WASM) and pass libft/test/purity.sh. */
#ifndef FT_STATS_H
#define FT_STATS_H

#include <stdint.h>

/* The k-th smallest (from 0) of values[0..count), by quickselect (Hoare
 * partition). Reorders values. count must be at least 1 and k below
 * count. Returns that value. */
float ft_select_kth_float(float* values, int64_t count, int64_t k);

/* The same as ft_select_kth_float, for doubles. */
double ft_select_kth_double(double* values, int64_t count, int64_t k);

/* qsort's comparison for ascending doubles: -1, 0 or 1. */
int ft_compare_doubles(const void* first, const void* second);

/* value limited to low..high (low when value is below low, high when it
 * is above high, else value itself). */
double ft_clamp(double value, double low, double high);

#endif
