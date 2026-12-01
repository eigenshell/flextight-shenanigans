/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_sharpness.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define FOCUS_BAND_CANDIDATES 9
#define FOCUS_BAND_HALF_MM 0.5
#define FOCUS_BAND_INSET_MM 2.0
#define SOBEL_RAMP_STEP_DIVISOR 8
#define BASE_MEDIAN_BINS 4096
#define BASE_MEDIAN_TOP_TRANSMITTANCE 2.0
#define SHOT_NOISE_MAX_WHITE_SHARE 1.5

double ft_measure_green_sharpness(const float* transmittance_rgb, int lines,
                                  int px) {
  const float* t = transmittance_rgb;
  size_t i, n = (size_t)lines * px;
  float* gch = malloc((n ? n : 1) * sizeof *gch);
  double s;
  if(!gch) return NAN;
  for(i = 0; i < n; i++) gch[i] = t[i * 3 + 1];
  s = ft_measure_sharpness(gch, px, lines);
  free(gch);
  return s;
}

double ft_find_focus_band(const float* transmittance_rgb, int lines, int px,
                          const ft_axes* ax, const ft_job_frame* frame,
                          double* texture_score_out) {
  const float* t = transmittance_rgb;
  const ft_job_frame* f = frame;
  double* score = texture_score_out;
  double centres[FOCUS_BAND_CANDIDATES], textures[FOCUS_BAND_CANDIDATES],
    means[FOCUS_BAND_CANDIDATES], best_texture = 0;
  int count = 0;
  *score = 0;
  for(int k = 1; k <= FOCUS_BAND_CANDIDATES; k++) {
    double yc = f->along_start_mm +
                FOCUS_BAND_INSET_MM +
                (f->along_length_mm - 2 * FOCUS_BAND_INSET_MM) *
                  k /
                  (FOCUS_BAND_CANDIDATES + 1.0);
    long l0 =
      ft_get_index_from_mm(yc - FOCUS_BAND_HALF_MM, ax->line_0_centre_along_mm,
                           ax->mm_per_line, lines);
    long l1 =
      ft_get_index_from_mm(yc + FOCUS_BAND_HALF_MM, ax->line_0_centre_along_mm,
                           ax->mm_per_line, lines);
    long c0 = ft_get_index_from_mm(
      f->across_start_mm, ax->pixel_0_centre_across_mm, ax->mm_per_pixel, px);
    long c1 =
      ft_get_index_from_mm(f->across_start_mm + f->across_width_mm,
                           ax->pixel_0_centre_across_mm, ax->mm_per_pixel, px);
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
  double best_y = f->along_start_mm + f->along_length_mm / 2, brightest = -1;
  for(int k = 0; k < count; k++) {
    bool is_textured_too_little = textures[k] < best_texture / 2;
    if(is_textured_too_little || means[k] <= brightest) continue;
    brightest = means[k];
    best_y = centres[k];
    *score = textures[k];
  }
  return best_y;
}

static double get_3x3_box_sum(const float* image, uint32_t width, size_t y,
                              size_t x) {
  double box_sum = 0;
  for(size_t row = 0; row < 3; row++) {
    for(size_t column = 0; column < 3; column++) {
      box_sum += image[(y + row) * width + x + column];
    }
  }
  return box_sum;
}

double ft_measure_sharpness(const float* image, uint32_t width,
                            uint32_t height) {
  if(width < 5 || height < 5) return 0;
  size_t smooth_width = width - 2;
  size_t smooth_height = height - 2;
  float* smooth = malloc(smooth_width * smooth_height * sizeof *smooth);
  if(smooth == NULL) return NAN;

  double sum = 0;
  for(size_t y = 0; y < smooth_height; y++) {
    for(size_t x = 0; x < smooth_width; x++) {
      double box_sum = get_3x3_box_sum(image, width, y, x);
      smooth[y * smooth_width + x] = (float)(box_sum / 9);
      sum += box_sum / 9;
    }
  }
  double mean = sum / ((double)smooth_width * smooth_height);

  double gradient_sum = 0;
  int64_t gradient_count = 0;
  for(size_t y = 1; y < smooth_height - 1; y++) {
    for(size_t x = 1; x < smooth_width - 1; x++) {
      const float* row_above_at_x = smooth + (y - 1) * smooth_width + x;
      const float* row_at_x = row_above_at_x + smooth_width;
      const float* row_below_at_x = row_at_x + smooth_width;
      double gradient_x =
        (row_above_at_x[1] + 2.0 * row_at_x[1] + row_below_at_x[1]) -
        (row_above_at_x[-1] + 2.0 * row_at_x[-1] + row_below_at_x[-1]);
      double gradient_y =
        (row_below_at_x[-1] + 2.0 * row_below_at_x[0] + row_below_at_x[1]) -
        (row_above_at_x[-1] + 2.0 * row_above_at_x[0] + row_above_at_x[1]);
      gradient_sum += gradient_x * gradient_x + gradient_y * gradient_y;
      gradient_count++;
    }
  }
  free(smooth);
  if(mean > 0) {
    return sqrt(gradient_sum / gradient_count) /
           (SOBEL_RAMP_STEP_DIVISOR * mean);
  }
  return 0;
}

static float green_at(const float* t, uint32_t px, uint32_t y, uint32_t x) {
  return t[((size_t)y * px + x) * 3 + 1];
}

double ft_measure_grain_sharpness(const float* transmittance_rgb,
                                  uint32_t lines, uint32_t px,
                                  const float* dark_pair_variances,
                                  const float* white_pair_variances,
                                  const uint8_t* keep_mask_or_null) {
  const float* t = transmittance_rgb;
  const uint8_t* keep = keep_mask_or_null;
  double square_sum = 0, noise_sum = 0, value_sum = 0;
  uint64_t pairs = 0, pixels = 0;
  for(uint32_t y = 0; y < lines; y++) {
    for(uint32_t x = 0; x < px; x++) {
      size_t at = (size_t)y * px + x;
      if(keep != NULL && keep[at] == 0) continue;
      double here = green_at(t, px, y, x);
      value_sum += here;
      pixels++;
      if(x + 1 >= px || (keep != NULL && keep[at + 1] == 0)) continue;
      double there = green_at(t, px, y, x + 1);
      double level = (here + there) / 2;
      double white_share = level < 0 ? 0
                           : level > SHOT_NOISE_MAX_WHITE_SHARE
                             ? SHOT_NOISE_MAX_WHITE_SHARE
                             : level;
      square_sum += (here - there) * (here - there);
      noise_sum +=
        dark_pair_variances[x] +
        (white_pair_variances[x] - dark_pair_variances[x]) * white_share;
      pairs++;
    }
  }
  if(pairs < FT_GRAIN_PAIRS_MIN || pixels == 0) return NAN;
  double mean = value_sum / (double)pixels;
  if(!(mean > 0)) return NAN;
  double signal = (square_sum - noise_sum) / (double)pairs;
  return signal > 0 ? sqrt(signal) / mean : 0;
}

static double get_median_green_of_columns(const float* t, uint32_t lines,
                                          uint32_t px, uint32_t first_column,
                                          uint32_t end_column, uint32_t* bins) {
  uint64_t total = 0;
  for(uint32_t y = 0; y < lines; y++) {
    for(uint32_t x = first_column; x < end_column; x++) {
      double value = green_at(t, px, y, x);
      int32_t bin =
        (int32_t)(value / BASE_MEDIAN_TOP_TRANSMITTANCE * BASE_MEDIAN_BINS);
      if(bin < 0) bin = 0;
      if(bin >= BASE_MEDIAN_BINS) bin = BASE_MEDIAN_BINS - 1;
      bins[bin]++;
      total++;
    }
  }
  uint64_t seen = 0;
  uint32_t middle = 0;
  while(middle < BASE_MEDIAN_BINS) {
    seen += bins[middle];
    if(seen * 2 >= total) break;
    middle++;
  }
  return (middle + 0.5) * BASE_MEDIAN_TOP_TRANSMITTANCE / BASE_MEDIAN_BINS;
}

static void erode_once_dropping_the_border(const uint8_t* mask, uint8_t* eroded,
                                           uint32_t lines, uint32_t px) {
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
}

uint32_t ft_mark_base_pixels(const float* transmittance_rgb, uint32_t lines,
                             uint32_t px, uint32_t first_column,
                             uint32_t end_column_exclusive,
                             uint8_t* keep_mask_to_mark) {
  const float* t = transmittance_rgb;
  uint32_t end_column = end_column_exclusive;
  uint8_t* keep = keep_mask_to_mark;
  if(end_column > px) end_column = px;
  if(first_column >= end_column || lines == 0) return 0;
  size_t count = (size_t)lines * px;
  uint32_t* bins = calloc(BASE_MEDIAN_BINS, sizeof *bins);
  uint8_t* mask = calloc(count, 1);
  uint8_t* eroded = malloc(count);
  uint32_t marked = 0;
  if(bins == NULL || mask == NULL || eroded == NULL) goto cleanup;
  double median =
    get_median_green_of_columns(t, lines, px, first_column, end_column, bins);
  for(uint32_t y = 0; y < lines; y++) {
    for(uint32_t x = first_column; x < end_column; x++) {
      double value = green_at(t, px, y, x);
      mask[(size_t)y * px + x] =
        fabs(value - median) < FT_BASE_MEDIAN_SHARE_BAND * median;
    }
  }
  for(uint32_t pass = 0; pass < FT_BASE_ERODE_PIXELS; pass++) {
    erode_once_dropping_the_border(mask, eroded, lines, px);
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
