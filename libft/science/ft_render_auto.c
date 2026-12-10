/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_render_auto.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define HISTOGRAM_FIRST_DENSITY -0.2
#define HISTOGRAM_BIN_DENSITY 0.001
#define HISTOGRAM_BINS 4800
#define MAX_ESTIMATE_DENSITY 4.5
#define MIN_RANGE_DENSITY 0.05
#define MAX_SAMPLED_PIXELS 4e6
#define BLOCK_SIDE_PIXELS 4
#define REBATE_MARGIN_DIVISOR 50
#define INDEPENDENT_GRAIN_OFFSET_BLOCKS 2
enum { CHANNEL_LUMINANCE = 3, CHANNEL_MEAN_OF_THREE = 4 };
#define NO_SELECTION (-1)
#define SAME_AREA_MAX_DENSITY_DROP 0.15
#define HIGHLIGHT_QUANTILE 0.995
#define THINNEST_FILM_QUANTILE 0.005
#define DENSEST_FILM_QUANTILE 0.995
#define MEDIAN_QUANTILE 0.5
#define OPAQUE_MAX_TRANSMITTANCE 1e-4
#define SLIDE_OPAQUE_MAX_TRANSMITTANCE 3.98107e-5
#define METAL_MAX_TRANSMITTANCE 0.0025
#define NO_METAL_TEST (-1.0)
#define OPEN_BEAM_MIN_TRANSMITTANCE 0.9
#define NO_OPEN_BEAM_TEST 1e30
#define HIGHLIGHT_ABOVE_PAPER_WHITE_DENSITY 0.03
#define MAX_EXPOSURE_STOPS 6

typedef struct not_film_limits {
  double opaque_max_transmittance;
  double metal_max_transmittance;
  double open_beam_min_transmittance;
} not_film_limits;

static bool measure_block_is_not_film(const ft_image* image, uint32_t x,
                                      uint32_t y, const not_film_limits* limits,
                                      double floored_means[3]) {
  double* means = floored_means;
  bool is_bad = false;
  means[0] = 0;
  means[1] = 0;
  means[2] = 0;
  for(uint32_t row = 0; row < BLOCK_SIDE_PIXELS; row++) {
    for(uint32_t column = 0; column < BLOCK_SIDE_PIXELS; column++) {
      const float* pixel =
        image->pixels + 3 * ((size_t)(y + row) * image->width + x + column);
      for(uint32_t channel = 0; channel < 3; channel++) {
        means[channel] += pixel[channel];
      }
      double open_beam = limits->open_beam_min_transmittance;
      if(isfinite(pixel[0]) == false ||
         isfinite(pixel[1]) == false ||
         isfinite(pixel[2]) == false ||
         (pixel[0] > open_beam &&
          pixel[1] > open_beam &&
          pixel[2] > open_beam)) {
        is_bad = true;
      }
    }
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    means[channel] /= BLOCK_SIDE_PIXELS * BLOCK_SIDE_PIXELS;
    if(!(means[channel] >= FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
      means[channel] = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
    }
  }
  return is_bad;
}

static bool is_metal_or_next_to_metal(const ft_image* image, uint32_t x,
                                      uint32_t y,
                                      double metal_max_transmittance) {
  double metal = metal_max_transmittance;
  if(metal < 0) return false;
  for(int32_t step_y = -1; step_y <= 1; step_y++) {
    for(int32_t step_x = -1; step_x <= 1; step_x++) {
      int64_t left = (int64_t)x + step_x * BLOCK_SIDE_PIXELS;
      int64_t top = (int64_t)y + step_y * BLOCK_SIDE_PIXELS;
      int64_t last_left = (int64_t)image->width - BLOCK_SIDE_PIXELS;
      int64_t last_top = (int64_t)image->height - BLOCK_SIDE_PIXELS;
      if(left < 0) left = 0;
      if(left > last_left) left = last_left;
      if(top < 0) top = 0;
      if(top > last_top) top = last_top;
      double sums[3] = {0, 0, 0};
      for(uint32_t row = 0; row < BLOCK_SIDE_PIXELS; row++) {
        const float* pixel =
          image->pixels +
          3 * ((size_t)(top + row) * image->width + (size_t)left);
        for(uint32_t column = 0; column < BLOCK_SIDE_PIXELS; column++) {
          sums[0] += pixel[3 * column];
          sums[1] += pixel[3 * column + 1];
          sums[2] += pixel[3 * column + 2];
        }
      }
      double limit = metal * BLOCK_SIDE_PIXELS * BLOCK_SIDE_PIXELS;
      if(sums[0] <= limit && sums[1] <= limit && sums[2] <= limit) {
        return true;
      }
    }
  }
  return false;
}

static bool is_mean_not_film(const double means[3],
                             const not_film_limits* limits) {
  double opaque = limits->opaque_max_transmittance;
  double open_beam = limits->open_beam_min_transmittance;
  bool is_opaque =
    means[0] <= opaque && means[1] <= opaque && means[2] <= opaque;
  bool is_open_beam =
    means[0] > open_beam && means[1] > open_beam && means[2] > open_beam;
  return is_opaque || is_open_beam;
}

static double get_block_density(const double floored_means[3], uint32_t channel,
                                const float luminance_weights[3]) {
  const double* means = floored_means;
  const float* weights = luminance_weights;
  if(channel < 3) return -log10(means[channel]);
  if(channel == CHANNEL_LUMINANCE) {
    double luminance =
      weights[0] * means[0] + weights[1] * means[1] + weights[2] * means[2];
    if(!(luminance > FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
      luminance = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
    }
    return -log10(luminance);
  }
  double product_of_floored_means = means[0] * means[1] * means[2];
  return -log10(product_of_floored_means) / 3;
}

typedef struct histogram_request {
  uint32_t counted_channel;
  const float* luminance_weights;
  int32_t selection_channel_or_none;
  double selection_min_density;
  not_film_limits limits;
} histogram_request;

static uint64_t count_histogram(const ft_image* const* images,
                                uint32_t image_count,
                                const histogram_request* request,
                                uint32_t* histogram) {
  double pixel_count = 0;
  for(uint32_t index = 0; index < image_count; index++) {
    if(images[index]->pixels != NULL) {
      pixel_count += (double)images[index]->width * images[index]->height;
    }
  }
  uint32_t step =
    (uint32_t)ceil(BLOCK_SIDE_PIXELS * sqrt(pixel_count / MAX_SAMPLED_PIXELS));
  if(step < BLOCK_SIDE_PIXELS) step = BLOCK_SIDE_PIXELS;
  memset(histogram, 0, HISTOGRAM_BINS * sizeof *histogram);
  bool is_selecting = request->selection_channel_or_none != NO_SELECTION;
  double metal = request->limits.metal_max_transmittance;
  uint32_t blocks_wide = is_selecting ? 1 + INDEPENDENT_GRAIN_OFFSET_BLOCKS : 1;
  uint32_t neighbour_offset_pixels =
    INDEPENDENT_GRAIN_OFFSET_BLOCKS * BLOCK_SIDE_PIXELS;
  uint64_t total = 0;
  for(uint32_t index = 0; index < image_count; index++) {
    const ft_image* image = images[index];
    if(image->pixels == NULL) continue;
    uint32_t first_x = image->width / REBATE_MARGIN_DIVISOR;
    uint32_t end_x = image->width - image->width / REBATE_MARGIN_DIVISOR;
    uint32_t first_y = image->height / REBATE_MARGIN_DIVISOR;
    uint32_t end_y = image->height - image->height / REBATE_MARGIN_DIVISOR;
    for(uint32_t y = first_y; y + BLOCK_SIDE_PIXELS <= end_y; y += step) {
      for(uint32_t x = first_x; x + blocks_wide * BLOCK_SIDE_PIXELS <= end_x;
          x += step) {
        double means[3];
        if(measure_block_is_not_film(image, x, y, &request->limits, means) ||
           is_mean_not_film(means, &request->limits)) {
          continue;
        }
        if(is_selecting) {
          uint32_t selection = (uint32_t)request->selection_channel_or_none;
          if(get_block_density(means, selection, request->luminance_weights) <
               request->selection_min_density ||
             is_metal_or_next_to_metal(image, x, y, metal)) {
            continue;
          }
          uint32_t neighbour_x = x + neighbour_offset_pixels;
          if(measure_block_is_not_film(image, neighbour_x, y, &request->limits,
                                       means) ||
             is_mean_not_film(means, &request->limits) ||
             get_block_density(means, selection, request->luminance_weights) <
               request->selection_min_density - SAME_AREA_MAX_DENSITY_DROP ||
             is_metal_or_next_to_metal(image, neighbour_x, y, metal)) {
            continue;
          }
        } else if(is_metal_or_next_to_metal(image, x, y, metal)) {
          continue;
        }
        double bin = (get_block_density(means, request->counted_channel,
                                        request->luminance_weights) -
                      HISTOGRAM_FIRST_DENSITY) /
                     HISTOGRAM_BIN_DENSITY;
        if(!(bin >= 0)) bin = 0;
        if(bin > HISTOGRAM_BINS - 1) bin = HISTOGRAM_BINS - 1;
        histogram[(uint32_t)bin]++;
        total++;
      }
    }
  }
  return total;
}

static bool find_quantile_density(const uint32_t* histogram, uint64_t total,
                                  double quantile, double* density_out) {
  if(total == 0) return false;
  double wanted = quantile * (double)(total - 1);
  double cumulative = 0;
  uint32_t bin = 0;
  for(; bin < HISTOGRAM_BINS; bin++) {
    cumulative += histogram[bin];
    if(cumulative > wanted) break;
  }
  if(bin == HISTOGRAM_BINS) bin = HISTOGRAM_BINS - 1;
  *density_out = HISTOGRAM_FIRST_DENSITY + (bin + 0.5) * HISTOGRAM_BIN_DENSITY;
  return true;
}

int32_t ft_estimate_base_from_frames(const ft_image* const* pooled_frames,
                                     uint32_t frame_count, ft_render_mode mode,
                                     float base_density_out[3], ft_err* error) {
  uint32_t histogram[HISTOGRAM_BINS];
  bool is_slide = mode == FT_RENDER_SLIDE;
  for(uint32_t channel = 0; channel < 3; channel++) {
    histogram_request request = {
      .counted_channel = channel,
      .luminance_weights = NULL,
      .selection_channel_or_none = NO_SELECTION,
      .selection_min_density = 0,
      .limits = {.opaque_max_transmittance =
                   is_slide ? SLIDE_OPAQUE_MAX_TRANSMITTANCE : 0,
                 .metal_max_transmittance = NO_METAL_TEST,
                 .open_beam_min_transmittance =
                   is_slide ? NO_OPEN_BEAM_TEST : OPEN_BEAM_MIN_TRANSMITTANCE}};
    uint64_t total =
      count_histogram(pooled_frames, frame_count, &request, histogram);
    double quantile;
    if(find_quantile_density(
         histogram, total,
         is_slide ? DENSEST_FILM_QUANTILE : THINNEST_FILM_QUANTILE,
         &quantile) == false) {
      return ft_fail(error, "auto: no pixels for a film base estimate");
    }
    if(quantile > MAX_ESTIMATE_DENSITY) quantile = MAX_ESTIMATE_DENSITY;
    if(!(quantile > 0)) quantile = 0;
    base_density_out[channel] = (float)quantile;
  }
  return 0;
}

int32_t ft_estimate_recipe(const ft_image* const* pooled_frames,
                           uint32_t frame_count, ft_recipe* recipe,
                           ft_range_status range_status_out[3], ft_err* error) {
  uint32_t histogram[HISTOGRAM_BINS];
  bool is_bw = recipe->mode == FT_RENDER_BW;
  for(uint32_t channel = 0; channel < 3; channel++) {
    recipe->filtration_cc[channel] = 0;
    range_status_out[channel] = FT_RANGE_NOT_MEASURED;
  }
  if(recipe->mode == FT_RENDER_SLIDE) {
    recipe->print_exposure_stops = 0;
    return 0;
  }
  uint32_t selection = is_bw ? CHANNEL_LUMINANCE : CHANNEL_MEAN_OF_THREE;
  not_film_limits limits = {
    .opaque_max_transmittance = OPAQUE_MAX_TRANSMITTANCE,
    .metal_max_transmittance = METAL_MAX_TRANSMITTANCE,
    .open_beam_min_transmittance = NO_OPEN_BEAM_TEST};
  histogram_request request = {
    .counted_channel = selection,
    .luminance_weights = recipe->bw_luminance_weights,
    .selection_channel_or_none = NO_SELECTION,
    .selection_min_density = 0,
    .limits = limits};
  uint64_t total =
    count_histogram(pooled_frames, frame_count, &request, histogram);
  double highlight;
  if(find_quantile_density(histogram, total, HIGHLIGHT_QUANTILE, &highlight) ==
     false) {
    return ft_fail(error, "auto: no pixels to estimate from");
  }
  double minimum = highlight - HISTOGRAM_BIN_DENSITY / 2;

  uint32_t channel_count = is_bw ? 1 : 3;
  for(uint32_t channel = 0; channel < channel_count; channel++) {
    request.counted_channel = is_bw ? CHANNEL_LUMINANCE : channel;
    request.selection_channel_or_none = (int32_t)selection;
    request.selection_min_density = minimum;
    total = count_histogram(pooled_frames, frame_count, &request, histogram);
    double density;
    if(find_quantile_density(histogram, total, MEDIAN_QUANTILE, &density) ==
       false) {
      request.selection_channel_or_none = NO_SELECTION;
      request.selection_min_density = 0;
      total = count_histogram(pooled_frames, frame_count, &request, histogram);
      if(find_quantile_density(histogram, total, HIGHLIGHT_QUANTILE,
                               &density) == false) {
        return ft_fail(error, "auto: no pixels to estimate from");
      }
    }
    double range = density - recipe->base_or_slide_black_density[channel];
    range_status_out[channel] = FT_RANGE_MEASURED;
    if(!(range > MIN_RANGE_DENSITY)) {
      range = MIN_RANGE_DENSITY;
      range_status_out[channel] = FT_RANGE_AT_FLOOR;
    }
    if(range > MAX_ESTIMATE_DENSITY) {
      range = MAX_ESTIMATE_DENSITY;
      range_status_out[channel] = FT_RANGE_AT_CEILING;
    }
    recipe->highlight_above_base_density[channel] = (float)range;
  }
  if(is_bw) {
    recipe->highlight_above_base_density[1] =
      recipe->highlight_above_base_density[0];
    recipe->highlight_above_base_density[2] =
      recipe->highlight_above_base_density[0];
    range_status_out[1] = range_status_out[0];
    range_status_out[2] = range_status_out[0];
  }
  recipe->print_exposure_stops = ft_estimate_auto_exposure(recipe);
  return 0;
}

static double get_logit(double share) { return log(share / (1 - share)); }

float ft_estimate_auto_exposure(const ft_recipe* recipe) {
  double share = HIGHLIGHT_ABOVE_PAPER_WHITE_DENSITY /
                 (recipe->paper_black_density - recipe->paper_white_density);
  if(!(share > 1e-6)) share = 1e-6;
  if(share > 1 - 1e-6) share = 1 - 1e-6;
  double exposure = -(get_logit(share) / (4 * recipe->paper_grade) + 0.5) *
                    recipe->highlight_above_base_density[1] /
                    log10(2);
  if(!(recipe->paper_grade > 0) || isfinite(exposure) == false) exposure = 0;
  if(exposure > MAX_EXPOSURE_STOPS) exposure = MAX_EXPOSURE_STOPS;
  if(exposure < -MAX_EXPOSURE_STOPS) exposure = -MAX_EXPOSURE_STOPS;
  return (float)exposure;
}
