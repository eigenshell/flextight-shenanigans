/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_IMAGE_H
#define FT_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"

typedef struct ft_image {
  uint32_t width;
  uint32_t height;
  float* pixels;
  double output_ppi_or_0;
  int32_t film_or_minus_1;
  uint32_t frame_number_or_0;
  double xyz_to_rgb[9];
  bool has_noise_profile;
  double noise_profile[6];
  char make[32];
  char model[32];
  char description[256];
} ft_image;

void ft_init_image(ft_image* image);

int32_t ft_allocate_image(ft_image* image, uint32_t width, uint32_t height,
                          ft_err* error);

void ft_free_image(ft_image* image);

int32_t ft_rotate_image(const ft_image* image, int32_t clockwise_degrees,
                        ft_image* rotated, ft_err* error);

#endif
