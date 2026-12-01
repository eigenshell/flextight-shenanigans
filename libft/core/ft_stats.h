/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_STATS_H
#define FT_STATS_H

#include <stdint.h>

float ft_select_kth_float(float* values_reordered, int64_t count_at_least_1,
                          int64_t k_from_0_below_count);

double ft_clamp(double value, double low, double high);

double ft_encode_srgb(double value);
double ft_decode_srgb(double value);

#endif
