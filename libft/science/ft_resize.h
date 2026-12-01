/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_RESIZE_H
#define FT_RESIZE_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

void ft_get_resized_size(uint32_t width, uint32_t height,
                         double downscale_up_to_1, uint32_t* output_width_out,
                         uint32_t* output_height_out);

size_t ft_get_resize_scratch_bytes(uint32_t width, uint32_t height,
                                   uint32_t output_width,
                                   uint32_t output_height);

int32_t ft_resize(const float* input_rgb, uint32_t width, uint32_t height,
                  float* output_rgb, uint32_t output_width,
                  uint32_t output_height, void* scratch_8_byte_aligned,
                  ft_err* error);

#endif
