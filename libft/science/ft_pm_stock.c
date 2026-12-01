/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"

#define GREEN_CHANNEL 1

static int32_t measure_stock_roll_range(const void* parameters,
                                        const ft_print_frame* frames,
                                        uint32_t frame_count,
                                        ft_print_roll* roll, ft_err* error) {
  const ft_stock_film_parameters* stock = parameters;
  (void)error;
  if(roll->mode == FT_RENDER_SLIDE) return 0;
  double ratios[FT_MAX_FRAMES_PER_STRIP];
  for(uint32_t channel = 0; channel < 3; channel++) {
    double ratio = 1;
    if(roll->mode == FT_RENDER_NEGATIVE && channel != GREEN_CHANNEL) {
      if(stock->has_fixed_ratio) {
        ratio = stock->range_ratio_to_green[channel];
      } else {
        for(uint32_t index = 0; index < frame_count; index++) {
          ratios[index] = frames[index].own_auto_range_density[channel] /
                          frames[index].own_auto_range_density[GREEN_CHANNEL];
        }
        ratio = ft_sort_and_get_print_median(ratios, frame_count);
      }
    }
    roll->roll_range_density[channel] =
      (float)(stock->green_range_density * ratio);
  }
  roll->has_roll_range = true;
  return 0;
}

static void set_roll_range(const void* parameters, const ft_print_roll* roll,
                           const ft_print_frame* frame, ft_recipe* recipe) {
  (void)parameters;
  const float* range = roll->has_roll_range ? roll->roll_range_density
                                            : frame->own_auto_range_density;
  memcpy(recipe->highlight_above_base_density, range,
         sizeof recipe->highlight_above_base_density);
}

const ft_film_module ft_film_module_stock = {
  .name = "stock",
  .measure_roll_range = measure_stock_roll_range,
  .set_recipe_range = set_roll_range};
