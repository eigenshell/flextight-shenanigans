/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_image.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const double LINEAR_SRGB_FROM_XYZ_D65_IEC_61966_2_1[9] = {
  3.2404542, -1.5371385, -0.4985314, -0.9692660, 1.8760108,
  0.0415560, 0.0556434,  -0.2040259, 1.0572252,
};

void ft_init_image(ft_image* image) {
  memset(image, 0, sizeof *image);
  image->film_or_minus_1 = -1;
  memcpy(image->xyz_to_rgb, LINEAR_SRGB_FROM_XYZ_D65_IEC_61966_2_1,
         sizeof image->xyz_to_rgb);
  strcpy(image->make, "Imacon");
  strcpy(image->model, "Flextight Precision II");
}

static bool is_float_count_beyond_size_t(uint32_t width, uint32_t height) {
  double float_count_without_wrap = (double)width * height * 3;
  return float_count_without_wrap > (double)(SIZE_MAX / sizeof(float));
}

int32_t ft_allocate_image(ft_image* image, uint32_t width, uint32_t height,
                          ft_err* error) {
  if(width < 1 || height < 1) {
    return ft_fail(error, "image: bad size %ux%u", (unsigned)width,
                   (unsigned)height);
  }
  if(is_float_count_beyond_size_t(width, height)) {
    return ft_fail(error, "image: %ux%u is too large", (unsigned)width,
                   (unsigned)height);
  }
  image->pixels = calloc((size_t)width * height * 3, sizeof *image->pixels);
  if(image->pixels == NULL) {
    return ft_fail(error, "image: out of memory for %ux%u", (unsigned)width,
                   (unsigned)height);
  }
  image->width = width;
  image->height = height;
  return 0;
}

void ft_free_image(ft_image* image) {
  free(image->pixels);
  image->pixels = NULL;
  image->width = 0;
  image->height = 0;
}

int32_t ft_rotate_image(const ft_image* image, int32_t clockwise_degrees,
                        ft_image* rotated, ft_err* error) {
  if(clockwise_degrees != 0 &&
     clockwise_degrees != 90 &&
     clockwise_degrees != 180 &&
     clockwise_degrees != 270) {
    return ft_fail(error, "rotate: %d is not 0, 90, 180 or 270",
                   (int)clockwise_degrees);
  }
  bool is_quarter_turn = clockwise_degrees == 90 || clockwise_degrees == 270;
  uint32_t width = is_quarter_turn ? image->height : image->width;
  uint32_t height = is_quarter_turn ? image->width : image->height;
  *rotated = *image;
  rotated->pixels = NULL;
  if(ft_allocate_image(rotated, width, height, error) != 0) return -1;

  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t x = 0; x < width; x++) {
      uint32_t source_x;
      uint32_t source_y;
      switch(clockwise_degrees) {
        case 90:
          source_x = y;
          source_y = image->height - 1 - x;
          break;
        case 180:
          source_x = image->width - 1 - x;
          source_y = image->height - 1 - y;
          break;
        case 270:
          source_x = image->width - 1 - y;
          source_y = x;
          break;
        default:
          source_x = x;
          source_y = y;
          break;
      }
      const float* source =
        image->pixels + ((size_t)source_y * image->width + source_x) * 3;
      float* target = rotated->pixels + ((size_t)y * width + x) * 3;
      target[0] = source[0];
      target[1] = source[1];
      target[2] = source[2];
    }
  }
  return 0;
}
