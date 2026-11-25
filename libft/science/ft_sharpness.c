/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Moved here unchanged from ft/main.c (green_sharpness, textured_band),
 * apart from the names; ft_measure_sharpness unchanged from
 * core/ft_focus.c. */
#include "ft_sharpness.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "ft_geom.h"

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

/* most textured 1 mm band of a frame, by preview sharpness: centre (mm
 * along) returned, *score = its sharpness (0 if no band fits) */
double ft_measure_band_texture(const float* t, int lines, int px,
                               const ft_axes* ax, const ft_job_frame* f,
                               double* score) {
  double best_y = f->along_start_mm + f->length_mm / 2;
  int k;
  *score = 0;
  for(k = 1; k <= 9; k++) {
    double yc = f->along_start_mm + 2 + (f->length_mm - 4) * k / 10.0;
    long l0 =
      ft_get_index_from_mm(yc - 0.5, ax->first_line_mm, ax->mm_per_line, lines);
    long l1 =
      ft_get_index_from_mm(yc + 0.5, ax->first_line_mm, ax->mm_per_line, lines);
    long c0 = ft_get_index_from_mm(f->across_start_mm, ax->first_pixel_mm,
                                   ax->mm_per_pixel, px);
    long c1 = ft_get_index_from_mm(f->across_start_mm + f->width_mm,
                                   ax->first_pixel_mm, ax->mm_per_pixel, px);
    double s;
    float* band;
    long l, c;
    if(c0 < 0) /* across: the part inside the preview */
      c0 = 0;
    if(c1 > px) c1 = px;
    if(l0 < 0 || l1 > lines || l1 - l0 < 3 || c1 - c0 < 3) continue;
    band = malloc((size_t)(l1 - l0) * (c1 - c0) * sizeof *band);
    if(!band) continue;
    for(l = l0; l < l1; l++)
      for(c = c0; c < c1; c++)
        band[(size_t)(l - l0) * (c1 - c0) + (c - c0)] =
          t[((size_t)l * px + c) * 3 + 1];
    s = ft_measure_sharpness(band, (int)(c1 - c0), (int)(l1 - l0));
    free(band);
    if(s > *score) {
      *score = s;
      best_y = yc;
    }
  }
  return best_y;
}

/* the candidate bands of ft_find_focus_band (as ft_measure_band_texture) */
#define FOCUS_BAND_CANDIDATES 9

double ft_find_focus_band(const float* t, int lines, int px, const ft_axes* ax,
                          const ft_job_frame* f, double* score) {
  double centres[FOCUS_BAND_CANDIDATES], textures[FOCUS_BAND_CANDIDATES],
    means[FOCUS_BAND_CANDIDATES], best_texture = 0;
  int count = 0;
  *score = 0;
  for(int k = 1; k <= FOCUS_BAND_CANDIDATES; k++) {
    double yc = f->along_start_mm + 2 + (f->length_mm - 4) * k / 10.0;
    long l0 =
      ft_get_index_from_mm(yc - 0.5, ax->first_line_mm, ax->mm_per_line, lines);
    long l1 =
      ft_get_index_from_mm(yc + 0.5, ax->first_line_mm, ax->mm_per_line, lines);
    long c0 = ft_get_index_from_mm(f->across_start_mm, ax->first_pixel_mm,
                                   ax->mm_per_pixel, px);
    long c1 = ft_get_index_from_mm(f->across_start_mm + f->width_mm,
                                   ax->first_pixel_mm, ax->mm_per_pixel, px);
    if(c0 < 0) c0 = 0;
    if(c1 > px) c1 = px;
    if(l0 < 0 || l1 > lines || l1 - l0 < 3 || c1 - c0 < 3) continue;
    size_t width = (size_t)(c1 - c0), height = (size_t)(l1 - l0);
    float* band = malloc(width * height * sizeof *band);
    if(band == NULL) continue;
    double sum = 0;
    for(long l = l0; l < l1; l++) {
      for(long c = c0; c < c1; c++) {
        float v = t[((size_t)l * px + c) * 3 + 1];
        band[(size_t)(l - l0) * width + (size_t)(c - c0)] = v;
        sum += v;
      }
    }
    centres[count] = yc;
    textures[count] =
      ft_measure_sharpness(band, (uint32_t)width, (uint32_t)height);
    means[count] = sum / (double)(width * height);
    free(band);
    if(textures[count] > best_texture) best_texture = textures[count];
    count++;
  }
  double best_y = f->along_start_mm + f->length_mm / 2, brightest = -1;
  for(int k = 0; k < count; k++) {
    /* textured enough, then the most light */
    if(textures[k] < best_texture / 2 || means[k] <= brightest) continue;
    brightest = means[k];
    best_y = centres[k];
    *score = textures[k];
  }
  return best_y;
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

/* the green value of pixel x on line y of a lines x px x 3 image */
static float green_at(const float* t, uint32_t px, uint32_t y, uint32_t x) {
  return t[((size_t)y * px + x) * 3 + 1];
}

double ft_measure_grain_sharpness(const float* t, uint32_t lines, uint32_t px,
                                  const float* dark_pairs,
                                  const float* white_pairs,
                                  const uint8_t* keep) {
  double square_sum = 0, noise_sum = 0, value_sum = 0;
  uint64_t pairs = 0, pixels = 0;
  for(uint32_t y = 0; y < lines; y++) {
    for(uint32_t x = 0; x < px; x++) {
      size_t at = (size_t)y * px + x;
      if(keep != NULL && keep[at] == 0) continue;
      double here = green_at(t, px, y, x);
      value_sum += here;
      pixels++;
      /* the neighbour along the line */
      if(x + 1 >= px || (keep != NULL && keep[at + 1] == 0)) continue;
      double there = green_at(t, px, y, x + 1);
      double level = (here + there) / 2;
      /* the noise grows with the light (shot noise) between the dark
       * and the white lines' */
      double share = level < 0 ? 0 : level > 1.5 ? 1.5 : level;
      square_sum += (here - there) * (here - there);
      noise_sum += dark_pairs[x] + (white_pairs[x] - dark_pairs[x]) * share;
      pairs++;
    }
  }
  if(pairs < FT_GRAIN_PAIRS_MIN || pixels == 0) return NAN;
  double mean = value_sum / (double)pixels;
  if(!(mean > 0)) return NAN;
  double signal = (square_sum - noise_sum) / (double)pairs;
  return signal > 0 ? sqrt(signal) / mean : 0;
}

/* histogram bins over transmittance 0..2 for the base median */
#define BASE_BINS 4096
#define BASE_TOP 2.0

uint32_t ft_mark_base_pixels(const float* t, uint32_t lines, uint32_t px,
                             uint32_t first_column, uint32_t end_column,
                             uint8_t* keep) {
  if(end_column > px) end_column = px;
  if(first_column >= end_column || lines == 0) return 0;
  size_t count = (size_t)lines * px;
  uint32_t* bins = calloc(BASE_BINS, sizeof *bins);
  uint8_t* mask = calloc(count, 1);
  uint8_t* eroded = malloc(count);
  uint32_t marked = 0;
  if(bins == NULL || mask == NULL || eroded == NULL) goto cleanup;
  /* the columns' median green, from a histogram (fine to 1/2048) */
  uint64_t total = 0;
  for(uint32_t y = 0; y < lines; y++) {
    for(uint32_t x = first_column; x < end_column; x++) {
      double value = green_at(t, px, y, x);
      int32_t bin = (int32_t)(value / BASE_TOP * BASE_BINS);
      if(bin < 0) bin = 0;
      if(bin >= BASE_BINS) bin = BASE_BINS - 1;
      bins[bin]++;
      total++;
    }
  }
  uint64_t seen = 0;
  uint32_t middle = 0;
  while(middle < BASE_BINS) {
    seen += bins[middle];
    if(seen * 2 >= total) break;
    middle++;
  }
  double median = (middle + 0.5) * BASE_TOP / BASE_BINS;
  for(uint32_t y = 0; y < lines; y++) {
    for(uint32_t x = first_column; x < end_column; x++) {
      double value = green_at(t, px, y, x);
      mask[(size_t)y * px + x] = fabs(value - median) < FT_BASE_BAND * median;
    }
  }
  /* erode: a pixel stays when it and its four neighbours are marked
   * (the image's border never stays) */
  for(uint32_t pass = 0; pass < FT_BASE_ERODE; pass++) {
    for(uint32_t y = 0; y < lines; y++) {
      for(uint32_t x = 0; x < px; x++) {
        size_t at = (size_t)y * px + x;
        bool is_inside = y > 0 && x > 0 && y + 1 < lines && x + 1 < px;
        eroded[at] = is_inside &&
                     mask[at] &&
                     mask[at - 1] &&
                     mask[at + 1] &&
                     mask[at - px] &&
                     mask[at + px];
      }
    }
    uint8_t* swap = mask;
    mask = eroded;
    eroded = swap;
  }
  for(size_t at = 0; at < count; at++) {
    if(mask[at]) {
      keep[at] = 1;
      marked++;
    }
  }
cleanup:
  free(bins);
  free(mask);
  free(eroded);
  return marked;
}
