/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_render_private.h"

static const float SRGB_TO_REC2020[9] = {
  0.6274038959f, 0.3292830384f, 0.0433130657f, 0.0690972894f, 0.9195403951f,
  0.0113623156f, 0.0163914389f, 0.0880133079f, 0.8955952532f,
};
static const float REC709_LUMINANCE_WEIGHTS[3] = {0.2126f, 0.7152f, 0.0722f};
static const char CHANNEL_LETTERS_FOR_MESSAGES[] = "rgb";
#define GREEN_CHANNEL 1
#define DEFAULT_SLIDE_BLACK_DENSITY 3.0f

void ft_init_recipe(ft_recipe* recipe, ft_render_mode mode) {
  memset(recipe, 0, sizeof *recipe);
  recipe->mode = mode;
  for(uint32_t channel = 0; channel < 3; channel++) {
    recipe->base_or_slide_black_density[channel] =
      mode == FT_RENDER_SLIDE ? DEFAULT_SLIDE_BLACK_DENSITY : 0;
    recipe->highlight_above_base_density[channel] = 1;
  }
  recipe->paper_grade = 1.5f;
  recipe->paper_black_density = 2.0f;
  recipe->paper_white_density = 0;
  memcpy(recipe->bw_luminance_weights, REC709_LUMINANCE_WEIGHTS,
         sizeof recipe->bw_luminance_weights);
  memcpy(recipe->scanner_to_rec2020, SRGB_TO_REC2020,
         sizeof recipe->scanner_to_rec2020);
}

static bool is_within(double value, double low, double high) {
  return value >= low && value <= high;
}

static int32_t check_channel_values(const ft_recipe* recipe, ft_err* error) {
  double weight_sum = 0;
  for(uint32_t channel = 0; channel < 3; channel++) {
    char letter = CHANNEL_LETTERS_FOR_MESSAGES[channel];
    double base = recipe->base_or_slide_black_density[channel];
    double range = recipe->highlight_above_base_density[channel];
    double tint = recipe->filtration_cc[channel];
    double weight = recipe->bw_luminance_weights[channel];
    if(is_within(base, 0, 4.5) == false) {
      return ft_fail(error, "recipe: base %c = %g (0..4.5 D)", letter, base);
    }
    if(recipe->mode == FT_RENDER_SLIDE && base < 0.1) {
      return ft_fail(error, "recipe: base %c = %g: a slide's black is >= 0.1 D",
                     letter, base);
    }
    if(is_within(range, 0.05, 4.5) == false) {
      return ft_fail(error, "recipe: range %c = %g (0.05..4.5 D)", letter,
                     range);
    }
    if(is_within(tint, -50, 50) == false) {
      return ft_fail(error, "recipe: tint %c = %g (-50..50 CC)", letter, tint);
    }
    if(recipe->mode == FT_RENDER_BW && tint != 0) {
      return ft_fail(error, "recipe: tint must be 0 for b&w");
    }
    if(is_within(weight, 0, 1) == false) {
      return ft_fail(error, "recipe: bw weight %c = %g (0..1)", letter, weight);
    }
    weight_sum += weight;
  }
  if(is_within(weight_sum, 1 - 1e-3, 1 + 1e-3) == false) {
    return ft_fail(error, "recipe: bw weights sum to %g, not 1", weight_sum);
  }
  return 0;
}

int32_t ft_validate_recipe(const ft_recipe* recipe, ft_err* error) {
  if((int)recipe->mode < FT_RENDER_NEGATIVE ||
     (int)recipe->mode > FT_RENDER_BW) {
    return ft_fail(error, "recipe: unknown mode %d", (int)recipe->mode);
  }
  if(check_channel_values(recipe, error) != 0) return -1;
  if(is_within(recipe->print_exposure_stops, -6, 6) == false) {
    return ft_fail(error, "recipe: exposure %g (-6..6 stops)",
                   recipe->print_exposure_stops);
  }
  if(is_within(recipe->paper_grade, 0.2, 5) == false) {
    return ft_fail(error, "recipe: grade %g (0.2..5)", recipe->paper_grade);
  }
  if(is_within(recipe->paper_white_density, 0, 4) == false ||
     is_within(recipe->paper_black_density, 0, 4) == false ||
     !(recipe->paper_black_density > recipe->paper_white_density)) {
    return ft_fail(error,
                   "recipe: paper white %g, black %g (0 <= white < "
                   "black <= 4 D)",
                   recipe->paper_white_density, recipe->paper_black_density);
  }
  for(uint32_t index = 0; index < 9; index++) {
    if(isfinite(recipe->scanner_to_rec2020[index]) == false) {
      return ft_fail(error, "recipe: matrix entry %u is not finite",
                     (unsigned)index);
    }
  }
  return 0;
}

void ft_set_recipe_base(ft_recipe* recipe, const float density[3]) {
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(isfinite(density[channel]) == false) return;
  }
  if(recipe->mode != FT_RENDER_BW) {
    for(uint32_t channel = 0; channel < 3; channel++) {
      recipe->base_or_slide_black_density[channel] = density[channel];
    }
    return;
  }
  double luminance_transmittance = 0;
  for(uint32_t channel = 0; channel < 3; channel++) {
    luminance_transmittance +=
      recipe->bw_luminance_weights[channel] * pow(10, -density[channel]);
  }
  if(!(luminance_transmittance > FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
    luminance_transmittance = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
  }
  float luminance_density = (float)-log10(luminance_transmittance);
  for(uint32_t channel = 0; channel < 3; channel++) {
    recipe->base_or_slide_black_density[channel] = luminance_density;
  }
}

double ft_get_print_position(const ft_recipe* recipe, uint32_t channel,
                             double clamped_transmittance) {
  double fraction_of_range_above_base =
    (-log10(clamped_transmittance) -
     recipe->base_or_slide_black_density[channel]) /
    recipe->highlight_above_base_density[channel];
  double print_exposure_lift_density = recipe->print_exposure_stops * log10(2) +
                                       recipe->filtration_cc[channel] / 100.0;
  return 0.5 -
         fraction_of_range_above_base -
         print_exposure_lift_density /
           recipe->highlight_above_base_density[GREEN_CHANNEL];
}

static double render_film(const ft_recipe* recipe, uint32_t channel,
                          double transmittance) {
  if(!(transmittance >= FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
    transmittance = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
  }
  if(transmittance > FT_RENDER_MAX_TRANSMITTANCE) {
    transmittance = FT_RENDER_MAX_TRANSMITTANCE;
  }
  if(recipe->mode == FT_RENDER_SLIDE) {
    double black = pow(10, -recipe->base_or_slide_black_density[channel]);
    return (transmittance - black) /
           (1 - black) *
           pow(2, recipe->print_exposure_stops) *
           pow(10, recipe->filtration_cc[channel] / 100.0);
  }
  double position = ft_get_print_position(recipe, channel, transmittance);
  double paper_blackness = 1 / (1 + exp(-4 * recipe->paper_grade * position));
  double paper_density =
    recipe->paper_white_density +
    (recipe->paper_black_density - recipe->paper_white_density) *
      paper_blackness;
  return pow(10, -(paper_density - recipe->paper_white_density));
}

static double clip_to_unit_range(double value) {
  if(!(value > 0)) return 0;
  if(value >= 1) return 1;
  return value;
}

void ft_render_pixel_directly(const ft_recipe* valid_recipe,
                              const float transmittance[3],
                              float linear_rec2020[3]) {
  const ft_recipe* recipe = valid_recipe;
  const float* input = transmittance;
  float* output = linear_rec2020;
  if(recipe->mode == FT_RENDER_BW) {
    const float* weights = recipe->bw_luminance_weights;
    double luminance = weights[0] * (double)input[0] +
                       weights[1] * (double)input[1] +
                       weights[2] * (double)input[2];
    float value =
      (float)clip_to_unit_range(render_film(recipe, GREEN_CHANNEL, luminance));
    output[0] = value;
    output[1] = value;
    output[2] = value;
    return;
  }
  double linear[3];
  for(uint32_t channel = 0; channel < 3; channel++) {
    linear[channel] = render_film(recipe, channel, input[channel]);
  }
  const float* m = recipe->scanner_to_rec2020;
  for(uint32_t channel = 0; channel < 3; channel++) {
    double mixed = m[3 * channel] * linear[0] +
                   m[3 * channel + 1] * linear[1] +
                   m[3 * channel + 2] * linear[2];
    output[channel] = (float)clip_to_unit_range(mixed);
  }
}

static float float_from_bits(uint32_t bits) {
  float value;
  memcpy(&value, &bits, sizeof value);
  return value;
}

static uint32_t bits_of_float(float value) {
  uint32_t bits;
  memcpy(&bits, &value, sizeof bits);
  return bits;
}

static uint32_t get_input_node_below(uint32_t transmittance_bits) {
  return (transmittance_bits >> FT_RENDER_INPUT_SHIFT) -
         FT_RENDER_INPUT_FIRST_KEY;
}

static float get_fraction_past_input_node(uint32_t transmittance_bits) {
  uint32_t bits_below_node_key =
    transmittance_bits & ((1u << FT_RENDER_INPUT_SHIFT) - 1);
  return (float)bits_below_node_key * (1.0f / (1u << FT_RENDER_INPUT_SHIFT));
}

float ft_get_render_input_node_transmittance(uint32_t node_index) {
  return float_from_bits((FT_RENDER_INPUT_FIRST_KEY + node_index)
                         << FT_RENDER_INPUT_SHIFT);
}

void ft_compile_render_except_input_tables(const ft_recipe* valid_recipe,
                                           ft_render* render) {
  const ft_recipe* recipe = valid_recipe;
  render->mode = recipe->mode;
  memcpy(render->bw_luminance_weights, recipe->bw_luminance_weights,
         sizeof render->bw_luminance_weights);
  memcpy(render->scanner_to_rec2020, recipe->scanner_to_rec2020,
         sizeof render->scanner_to_rec2020);
  for(uint32_t channel = 0; channel < 3; channel++) {
    bool is_unused_bw_channel =
      recipe->mode == FT_RENDER_BW && channel != GREEN_CHANNEL;
    if(is_unused_bw_channel) {
      memset(render->film_to_linear[channel], 0,
             sizeof render->film_to_linear[channel]);
      memset(render->output_curve[channel], 0,
             sizeof render->output_curve[channel]);
      continue;
    }
    for(uint32_t index = 0; index < FT_RENDER_OUTPUT_CURVE_SIZE; index++) {
      double sqrt_value = (double)index / (FT_RENDER_OUTPUT_CURVE_SIZE - 1);
      render->output_curve[channel][index] =
        (float)clip_to_unit_range(sqrt_value * sqrt_value);
    }
  }
}

int32_t ft_compile_render(const ft_recipe* recipe, ft_render* render,
                          ft_err* error) {
  if(ft_validate_recipe(recipe, error) != 0) return -1;
  ft_compile_render_except_input_tables(recipe, render);
  for(uint32_t channel = 0; channel < 3; channel++) {
    bool is_unused_bw_channel =
      recipe->mode == FT_RENDER_BW && channel != GREEN_CHANNEL;
    if(is_unused_bw_channel) continue;
    for(uint32_t index = 0; index < FT_RENDER_INPUT_SIZE; index++) {
      render->film_to_linear[channel][index] = (float)render_film(
        recipe, channel, ft_get_render_input_node_transmittance(index));
    }
  }
  return 0;
}

static float look_up_input_linear_between_nodes(const float* table,
                                                float transmittance) {
  if(!(transmittance >= (float)FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
    transmittance = (float)FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
  }
  if(transmittance > FT_RENDER_MAX_TRANSMITTANCE) {
    transmittance = FT_RENDER_MAX_TRANSMITTANCE;
  }
  uint32_t bits = bits_of_float(transmittance);
  uint32_t node = get_input_node_below(bits);
  float fraction = get_fraction_past_input_node(bits);
  return table[node] + (table[node + 1] - table[node]) * fraction;
}

static float look_up_sqrt_indexed_output(const float* table, float value) {
  if(!(value > 0)) return table[0];
  if(value >= 1) return table[FT_RENDER_OUTPUT_CURVE_SIZE - 1];
  float position = sqrtf(value) * (FT_RENDER_OUTPUT_CURVE_SIZE - 1);
  int32_t index = (int32_t)position;
  if(index > FT_RENDER_OUTPUT_CURVE_SIZE - 2) {
    index = FT_RENDER_OUTPUT_CURVE_SIZE - 2;
  }
  return table[index] +
         (table[index + 1] - table[index]) * (position - (float)index);
}

void ft_apply_render(const ft_render* render, const float* transmittance,
                     float* linear_rec2020, size_t pixel_count) {
  for(size_t pixel = 0; pixel < pixel_count; pixel++) {
    const float* source = transmittance + 3 * pixel;
    float* target = linear_rec2020 + 3 * pixel;
    if(render->mode == FT_RENDER_BW) {
      const float* w = render->bw_luminance_weights;
      float luminance = w[0] * source[0] + w[1] * source[1] + w[2] * source[2];
      float value = look_up_sqrt_indexed_output(
        render->output_curve[GREEN_CHANNEL],
        look_up_input_linear_between_nodes(
          render->film_to_linear[GREEN_CHANNEL], luminance));
      target[0] = value;
      target[1] = value;
      target[2] = value;
      continue;
    }
    float source_copy[3] = {source[0], source[1], source[2]};
    float linear[3];
    for(uint32_t channel = 0; channel < 3; channel++) {
      linear[channel] = look_up_input_linear_between_nodes(
        render->film_to_linear[channel], source_copy[channel]);
    }
    const float* m = render->scanner_to_rec2020;
    for(uint32_t channel = 0; channel < 3; channel++) {
      target[channel] = look_up_sqrt_indexed_output(
        render->output_curve[channel], m[3 * channel] * linear[0] +
                                         m[3 * channel + 1] * linear[1] +
                                         m[3 * channel + 2] * linear[2]);
    }
  }
}
