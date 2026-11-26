/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Moved here unchanged from ft/main.c (green_sharpness), apart from the
 * name; ft_measure_sharpness unchanged from core/ft_focus.c. */
#include "ft_sharpness.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

/* sharpness of the green channel of a lines x px RGB image; NaN when out
 * of memory (ft_find_peak refuses non-finite values) */
double ft_measure_green_sharpness(const float* t, int lines, int px) {
  size_t i, n = (size_t)lines * px;
  float* gch = malloc((n ? n : 1) * sizeof *gch);
  double s;
  if(!gch) return NAN;
  for(i = 0; i < n; i++) gch[i] = t[i * 3 + 1];
  s = ft_measure_sharpness(gch, px, lines);
  free(gch);
  return s;
}

/* Tenengrad on a 3x3-box-denoised image, over its mean: Sobel x and y
 * on the smoothed pixels with full box support, rms magnitude / 8 (a
 * ramp's per-pixel step) / mean. Dividing by the window mean, not by
 * each pixel (log gradient), keeps dense film from inflating its noise:
 * on a dense slide the log gradient was flat across a whole focus sweep
 * (hardware 2026-10-13). */
double ft_measure_sharpness(const float* image, uint32_t width,
                            uint32_t height) {
  if(width < 5 || height < 5) return 0;
  /* the box filter needs a pixel on every side, so it loses the border */
  size_t smooth_width = width - 2;
  size_t smooth_height = height - 2;
  float* smooth = malloc(smooth_width * smooth_height * sizeof *smooth);
  if(smooth == NULL) return NAN;

  /* smooth[y][x] = the 3x3 mean around image[y + 1][x + 1] */
  double sum = 0;
  for(size_t y = 0; y < smooth_height; y++) {
    for(size_t x = 0; x < smooth_width; x++) {
      double box_sum = 0;
      for(size_t row = 0; row < 3; row++) {
        for(size_t column = 0; column < 3; column++) {
          box_sum += image[(y + row) * width + x + column];
        }
      }
      smooth[y * smooth_width + x] = (float)(box_sum / 9);
      sum += box_sum / 9;
    }
  }
  double mean = sum / ((double)smooth_width * smooth_height);

  /* Sobel on the smoothed image, again skipping its border */
  double gradient_sum = 0;
  int64_t gradient_count = 0;
  for(size_t y = 1; y < smooth_height - 1; y++) {
    for(size_t x = 1; x < smooth_width - 1; x++) {
      /* the rows above, at and below (y, x); [-1] and [1] are the
       * pixels left and right of x */
      const float* up = smooth + (y - 1) * smooth_width + x;
      const float* middle = up + smooth_width;
      const float* down = middle + smooth_width;
      double gradient_x = (up[1] + 2.0 * middle[1] + down[1]) -
                          (up[-1] + 2.0 * middle[-1] + down[-1]);
      double gradient_y =
        (down[-1] + 2.0 * down[0] + down[1]) - (up[-1] + 2.0 * up[0] + up[1]);
      gradient_sum += gradient_x * gradient_x + gradient_y * gradient_y;
      gradient_count++;
    }
  }
  free(smooth);
  if(mean > 0) return sqrt(gradient_sum / gradient_count) / (8 * mean);
  return 0;
}
