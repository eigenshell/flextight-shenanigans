/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_NR_BACKEND_H
#define FT_NR_BACKEND_H

#include <stddef.h>
#include <stdint.h>

size_t ft_get_noise_reduction_scratch_bytes(uint32_t width, uint32_t height);

void ft_reduce_sensor_noise(float* rgb_in_place, uint32_t width,
                            uint32_t height,
                            const double variance_slope_offset_rgb[6],
                            double luma_threshold_sigmas,
                            double chroma_threshold_sigmas, void* scratch);

#endif
