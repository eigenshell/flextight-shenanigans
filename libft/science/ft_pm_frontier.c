/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"

#define BLOCK_SIDE_PIXELS 4
#define REBATE_MARGIN_DIVISOR 50
#define OPEN_BEAM_MIN_TRANSMITTANCE 0.9
#define OPAQUE_MAX_TRANSMITTANCE 1e-4
#define GREEN_CHANNEL 1

static bool get_block_means_if_finite(const ft_image* image, uint32_t x,
                                      uint32_t y, double means[3]) {
  means[0] = 0;
  means[1] = 0;
  means[2] = 0;
  bool is_finite = true;
  for(uint32_t row = 0; row < BLOCK_SIDE_PIXELS; row++) {
    for(uint32_t column = 0; column < BLOCK_SIDE_PIXELS; column++) {
      const float* pixel =
        image->pixels + 3 * ((size_t)(y + row) * image->width + x + column);
      for(uint32_t channel = 0; channel < 3; channel++) {
        if(isfinite(pixel[channel]) == false) is_finite = false;
        means[channel] += pixel[channel];
      }
    }
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    means[channel] /= BLOCK_SIDE_PIXELS * BLOCK_SIDE_PIXELS;
  }
  return is_finite;
}

static double get_floored_density(double transmittance) {
  if(!(transmittance > FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
    transmittance = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
  }
  return -log10(transmittance);
}

static int32_t measure_frontier_frame_means(const void* parameters,
                                            const ft_recipe* recipe,
                                            const ft_image* image,
                                            ft_print_frame* frame,
                                            ft_err* error) {
  const ft_frontier_parameters* frontier = parameters;
  bool is_bw = recipe->mode == FT_RENDER_BW;
  if(recipe->mode == FT_RENDER_SLIDE) {
    return ft_fail(error, "frontier: colour negatives and b&w only");
  }
  double unsaturated_sums[3] = {0, 0, 0};
  double all_sums[3] = {0, 0, 0};
  uint64_t unsaturated_count = 0;
  uint64_t all_count = 0;
  uint32_t first_x = image->width / REBATE_MARGIN_DIVISOR;
  uint32_t end_x = image->width - image->width / REBATE_MARGIN_DIVISOR;
  uint32_t first_y = image->height / REBATE_MARGIN_DIVISOR;
  uint32_t end_y = image->height - image->height / REBATE_MARGIN_DIVISOR;
  for(uint32_t y = first_y; y + BLOCK_SIDE_PIXELS <= end_y;
      y += BLOCK_SIDE_PIXELS) {
    for(uint32_t x = first_x; x + BLOCK_SIDE_PIXELS <= end_x;
        x += BLOCK_SIDE_PIXELS) {
      double means[3];
      if(get_block_means_if_finite(image, x, y, means) == false) continue;
      bool is_open_beam = means[0] > OPEN_BEAM_MIN_TRANSMITTANCE &&
                          means[1] > OPEN_BEAM_MIN_TRANSMITTANCE &&
                          means[2] > OPEN_BEAM_MIN_TRANSMITTANCE;
      bool is_opaque = means[0] < OPAQUE_MAX_TRANSMITTANCE &&
                       means[1] < OPAQUE_MAX_TRANSMITTANCE &&
                       means[2] < OPAQUE_MAX_TRANSMITTANCE;
      if(is_open_beam || is_opaque) continue;
      double green_referenced_densities[3];
      double* densities = green_referenced_densities;
      if(is_bw) {
        const float* weights = recipe->bw_luminance_weights;
        double luminance =
          weights[0] * means[0] + weights[1] * means[1] + weights[2] * means[2];
        double density = get_floored_density(luminance) -
                         recipe->base_or_slide_black_density[GREEN_CHANNEL];
        densities[0] = density;
        densities[1] = density;
        densities[2] = density;
      } else {
        for(uint32_t channel = 0; channel < 3; channel++) {
          densities[channel] =
            (get_floored_density(means[channel]) -
             recipe->base_or_slide_black_density[channel]) /
            recipe->highlight_above_base_density[channel] *
            recipe->highlight_above_base_density[GREEN_CHANNEL];
        }
      }
      double mean = (densities[0] + densities[1] + densities[2]) / 3;
      all_count++;
      for(uint32_t channel = 0; channel < 3; channel++) {
        all_sums[channel] += densities[channel];
      }
      double limit = frontier->max_channel_deviation_density;
      bool is_saturated = fabs(densities[0] - mean) > limit ||
                          fabs(densities[1] - mean) > limit ||
                          fabs(densities[2] - mean) > limit;
      if(is_saturated) continue;
      unsaturated_count++;
      for(uint32_t channel = 0; channel < 3; channel++) {
        unsaturated_sums[channel] += densities[channel];
      }
    }
  }
  if(all_count == 0) {
    return ft_fail(error, "frontier: no film pixels to measure");
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(unsaturated_count > 0) {
      frame->mean_green_referenced_density_above_base[channel] =
        unsaturated_sums[channel] / unsaturated_count;
    } else {
      frame->mean_green_referenced_density_above_base[channel] =
        all_sums[channel] / all_count;
    }
  }
  return 0;
}

static double get_channel_mean(const double values[3]) {
  return (values[0] + values[1] + values[2]) / 3;
}

static int32_t measure_frontier_roll_references(const void* parameters,
                                                const ft_print_frame* frames,
                                                uint32_t frame_count,
                                                ft_print_roll* roll,
                                                ft_err* error) {
  const ft_frontier_parameters* frontier = parameters;
  double values[FT_MAX_FRAMES_PER_STRIP];
  (void)error;
  for(uint32_t index = 0; index < frame_count; index++) {
    values[index] =
      get_channel_mean(frames[index].mean_green_referenced_density_above_base);
  }
  roll->balance_reference_density =
    ft_sort_and_get_print_median(values, frame_count);
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(frame_count < frontier->min_frames_for_roll_colour ||
       roll->mode == FT_RENDER_BW) {
      roll->balance_reference_colour[channel] =
        roll->mode == FT_RENDER_BW ? 0
                                   : frontier->short_roll_aim_colour[channel];
      continue;
    }
    for(uint32_t index = 0; index < frame_count; index++) {
      values[index] =
        frames[index].mean_green_referenced_density_above_base[channel] -
        get_channel_mean(
          frames[index].mean_green_referenced_density_above_base);
    }
    roll->balance_reference_colour[channel] =
      ft_sort_and_get_print_median(values, frame_count);
  }
  return 0;
}

static void set_frontier_auto_filtration(const void* parameters,
                                         const ft_print_roll* roll,
                                         const ft_print_frame* frame,
                                         const ft_recipe* recipe,
                                         ft_print_auto* automatic) {
  const ft_frontier_parameters* frontier = parameters;
  (void)recipe;
  memset(automatic, 0, sizeof *automatic);
  double frame_neutral =
    get_channel_mean(frame->mean_green_referenced_density_above_base);
  double density_lift =
    (frontier->aim_print_density - roll->balance_reference_density) +
    frontier->density_correction_share *
      (roll->balance_reference_density - frame_neutral);
  automatic->exposure_stops = (float)(density_lift / log10(2));
  if(roll->mode == FT_RENDER_BW) return;

  double reference_neutral = get_channel_mean(roll->balance_reference_colour);
  double deviations[3];
  for(uint32_t channel = 0; channel < 3; channel++) {
    deviations[channel] =
      (frame->mean_green_referenced_density_above_base[channel] -
       frame_neutral) -
      (roll->balance_reference_colour[channel] - reference_neutral);
  }
  double deviation_neutral = get_channel_mean(deviations);
  double corrections[3];
  double largest = 0;
  for(uint32_t channel = 0; channel < 3; channel++) {
    corrections[channel] = frontier->colour_correction_share *
                           (deviations[channel] - deviation_neutral);
    if(fabs(corrections[channel]) > largest) {
      largest = fabs(corrections[channel]);
    }
  }
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(largest > frontier->max_colour_correction_density) {
      corrections[channel] *= frontier->max_colour_correction_density / largest;
    }
    automatic->tint_cc[channel] =
      (float)(-100 *
              ((roll->balance_reference_colour[channel] - reference_neutral) +
               corrections[channel]));
  }
}

const ft_balance_module ft_balance_module_frontier = {
  .name = "frontier",
  .measure_frame_means = measure_frontier_frame_means,
  .measure_roll_references = measure_frontier_roll_references,
  .set_frame_auto_filtration = set_frontier_auto_filtration};
