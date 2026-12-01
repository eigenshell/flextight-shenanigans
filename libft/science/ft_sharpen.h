/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SHARPEN_H
#define FT_SHARPEN_H

#include <stddef.h>
#include <stdint.h>

#define FT_SHARPEN_SOFT_THRESHOLD_LIGHTNESS 0.004
#define FT_SHARPEN_CLAMP_RANGE_SHARE 0.10

size_t ft_get_sharpen_scratch_bytes(uint32_t width, uint32_t height);

void ft_sharpen(float* rgb_in_place, uint32_t width, uint32_t height,
                double amount, double resize_scale_up_to_1, void* scratch);

#endif
