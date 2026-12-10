/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"

#define GREEN_CHANNEL 1

static bool is_ratio_measured(const ft_own_range* own, uint32_t channel) {
  return own->status[channel] == FT_RANGE_MEASURED &&
         own->status[GREEN_CHANNEL] == FT_RANGE_MEASURED;
}

static int32_t fail_for_the_first_frame(const ft_own_range* first,
                                        uint32_t channel, ft_err* error) {
  uint32_t failed =
    first->status[GREEN_CHANNEL] != FT_RANGE_MEASURED ? GREEN_CHANNEL : channel;
  return ft_fail_unmeasured_range(failed, first->status[failed], error);
}

static int32_t measure_stock_roll_range(const void* parameters,
                                        const ft_print_frame* frames,
                                        uint32_t frame_count,
                                        ft_print_roll* roll, ft_err* error) {
  const ft_stock_film_parameters* stock = parameters;
  if(roll->mode == FT_RENDER_SLIDE) return 0;
  double ratios[FT_MAX_FRAMES_PER_STRIP];
  for(uint32_t channel = 0; channel < 3; channel++) {
    double ratio = 1;
    if(roll->mode == FT_RENDER_NEGATIVE && channel != GREEN_CHANNEL) {
      if(stock->has_fixed_ratio) {
        ratio = stock->range_ratio_to_green[channel];
      } else {
        uint32_t measured_count = 0;
        for(uint32_t index = 0; index < frame_count; index++) {
          const ft_own_range* own = &frames[index].own_auto_range;
          if(is_ratio_measured(own, channel) == false) continue;
          ratios[measured_count++] = own->density_above_base[channel] /
                                     own->density_above_base[GREEN_CHANNEL];
        }
        if(measured_count == 0) {
          return fail_for_the_first_frame(&frames[0].own_auto_range, channel,
                                          error);
        }
        ratio = ft_sort_and_get_print_median(ratios, measured_count);
      }
    }
    roll->roll_range_density[channel] =
      (float)(stock->green_range_density * ratio);
  }
  roll->has_roll_range = true;
  return 0;
}

static int32_t set_roll_range(const void* parameters, const ft_print_roll* roll,
                              const ft_print_frame* frame, ft_recipe* recipe,
                              ft_err* error) {
  (void)parameters;
  (void)frame;
  (void)error;
  if(roll->has_roll_range) {
    memcpy(recipe->highlight_above_base_density, roll->roll_range_density,
           sizeof recipe->highlight_above_base_density);
  }
  return 0;
}

const ft_film_module ft_film_module_stock = {
  .name = "stock",
  .measure_roll_range = measure_stock_roll_range,
  .set_recipe_range = set_roll_range};
