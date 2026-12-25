/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_pm.h"
#include "ft_print_private.h"
#include "ft_render_auto.h"
#include "ft_resize.h"
#include "ft_stats.h"

#define MAX_EXPOSURE_STOPS 6
#define MAX_TINT_CC 50
#define GREEN_CHANNEL 1
#define STOPS_THAT_PRINT_A_NEGATIVE_FILLING_THE_RANGE_NORMALLY 0.34

static void sort_few_values_ascending(double* values, uint32_t count) {
  for(uint32_t index = 1; index < count; index++) {
    double value = values[index];
    uint32_t position = index;
    while(position > 0 && values[position - 1] > value) {
      values[position] = values[position - 1];
      position--;
    }
    values[position] = value;
  }
}

double ft_sort_and_get_print_median(double* values, uint32_t count) {
  sort_few_values_ascending(values, count);
  if(count % 2 == 1) return values[count / 2];
  return (values[count / 2 - 1] + values[count / 2]) / 2;
}

int32_t ft_fail_unmeasured_range(uint32_t channel, ft_range_status status,
                                 ft_err* error) {
  static const char* const CHANNEL_NAMES[3] = {"red", "green", "blue"};
  if(status == FT_RANGE_AT_CEILING) {
    return ft_fail(error, "print: %s highlight over 4.5 D",
                   CHANNEL_NAMES[channel]);
  }
  return ft_fail(error, "print: no %s highlight above the film base",
                 CHANNEL_NAMES[channel]);
}

void ft_get_print_proxy_size(uint32_t width, uint32_t height,
                             uint32_t* proxy_width, uint32_t* proxy_height) {
  uint32_t long_side = width > height ? width : height;
  if(long_side <= FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS) {
    *proxy_width = width;
    *proxy_height = height;
    return;
  }
  ft_get_resized_size(width, height,
                      (double)FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS / long_side,
                      proxy_width, proxy_height);
}

static void make_recipe_before_film_and_balance(const ft_emulsion* emulsion,
                                                const float base[3],
                                                ft_recipe* recipe) {
  ft_init_recipe(recipe, emulsion->mode);
  memcpy(recipe->base_or_slide_black_density, base,
         sizeof recipe->base_or_slide_black_density);
  emulsion->print->set_recipe_paper(emulsion->print_parameters, recipe);
  emulsion->output->set_recipe_matrix(emulsion->output_parameters, recipe);
}

static int32_t measure_own_ranges(const ft_recipe* skeleton,
                                  const ft_image* const* stats_proxies,
                                  uint32_t frame_count, ft_print_frame* frames,
                                  ft_err* error) {
  for(uint32_t index = 0; index < frame_count; index++) {
    const ft_image* one[1] = {stats_proxies[index]};
    memset(&frames[index], 0, sizeof frames[index]);
    ft_recipe recipe = *skeleton;
    ft_own_range* own = &frames[index].own_auto_range;
    if(ft_estimate_recipe(one, 1, &recipe, own->status, error) != 0) {
      return -1;
    }
    memcpy(own->density_above_base, recipe.highlight_above_base_density,
           sizeof own->density_above_base);
  }
  return 0;
}

static int32_t measure_balance_means(const ft_emulsion* emulsion,
                                     const ft_recipe* skeleton,
                                     const ft_print_roll* roll,
                                     const ft_image* const* stats_proxies,
                                     uint32_t frame_count,
                                     ft_print_frame* frames, ft_err* error) {
  const ft_film_module* film = emulsion->film;
  const ft_balance_module* balance = emulsion->balance;
  for(uint32_t index = 0; index < frame_count; index++) {
    ft_recipe recipe = *skeleton;
    if(film->set_recipe_range(emulsion->film_parameters, roll, &frames[index],
                              &recipe, error) != 0) {
      return -1;
    }
    if(balance->measure_frame_means(emulsion->balance_parameters, &recipe,
                                    stats_proxies[index], &frames[index],
                                    error) != 0) {
      return -1;
    }
  }
  return 0;
}

int32_t ft_measure_print_roll(const ft_emulsion* emulsion,
                              const float base_or_slide_black_density[3],
                              const ft_image* const* stats_proxies,
                              uint32_t frame_count, ft_print_frame* frames_out,
                              ft_print_roll* roll, ft_err* error) {
  ft_print_frame* frames = frames_out;
  if(frame_count < 1 || frame_count > FT_MAX_FRAMES_PER_STRIP) {
    return ft_fail(error, "print: %u frames (1..%d)", (unsigned)frame_count,
                   FT_MAX_FRAMES_PER_STRIP);
  }
  memset(roll, 0, sizeof *roll);
  roll->mode = emulsion->mode;
  ft_recipe skeleton;
  ft_init_recipe(&skeleton, emulsion->mode);
  ft_set_recipe_base(&skeleton, base_or_slide_black_density);
  memcpy(roll->base_or_slide_black_density,
         skeleton.base_or_slide_black_density,
         sizeof roll->base_or_slide_black_density);
  make_recipe_before_film_and_balance(
    emulsion, roll->base_or_slide_black_density, &skeleton);

  if(measure_own_ranges(&skeleton, stats_proxies, frame_count, frames, error) !=
     0) {
    return -1;
  }
  const ft_film_module* film = emulsion->film;
  if(film->measure_roll_range != NULL &&
     film->measure_roll_range(emulsion->film_parameters, frames, frame_count,
                              roll, error) != 0) {
    return -1;
  }
  const ft_balance_module* balance = emulsion->balance;
  if(balance->measure_frame_means != NULL &&
     measure_balance_means(emulsion, &skeleton, roll, stats_proxies,
                           frame_count, frames, error) != 0) {
    return -1;
  }
  if(balance->measure_roll_references != NULL &&
     balance->measure_roll_references(emulsion->balance_parameters, frames,
                                      frame_count, roll, error) != 0) {
    return -1;
  }
  return 0;
}

int32_t ft_check_print_clicks(const ft_emulsion* emulsion, ft_cmyd clicks,
                              ft_err* error) {
  const int32_t values[4] = {clicks.cyan, clicks.magenta, clicks.yellow,
                             clicks.density};
  static const char LETTERS[] = "CMYD";
  for(uint32_t index = 0; index < 4; index++) {
    if(values[index] < -FT_PRINT_CLICKS_MAX ||
       values[index] > FT_PRINT_CLICKS_MAX) {
      return ft_fail(error, "cmyd: %c %d is out of range (-%d..%d)",
                     LETTERS[index], (int)values[index], FT_PRINT_CLICKS_MAX,
                     FT_PRINT_CLICKS_MAX);
    }
  }
  bool has_colour =
    clicks.cyan != 0 || clicks.magenta != 0 || clicks.yellow != 0;
  if(emulsion->mode == FT_RENDER_BW && has_colour) {
    return ft_fail(error, "cmyd: %s is black and white: C, M and Y must be 0",
                   emulsion->id);
  }
  return 0;
}

static float clamp_symmetric(float value, float limit, bool* was_clamped) {
  if(value > limit) {
    *was_clamped = true;
    return limit;
  }
  if(value < -limit) {
    *was_clamped = true;
    return -limit;
  }
  return value;
}

int32_t ft_make_print_recipe(const ft_emulsion* emulsion,
                             const ft_print_roll* roll,
                             const ft_print_frame* frame, ft_cmyd clicks,
                             ft_recipe* recipe,
                             ft_print_auto* automatic_or_null,
                             bool* was_clamped_or_null, ft_err* error) {
  const int32_t colour_clicks[3] = {clicks.cyan, clicks.magenta, clicks.yellow};
  if(ft_check_print_clicks(emulsion, clicks, error) != 0) return -1;
  make_recipe_before_film_and_balance(
    emulsion, roll->base_or_slide_black_density, recipe);
  if(emulsion->film->set_recipe_range(emulsion->film_parameters, roll, frame,
                                      recipe, error) != 0) {
    return -1;
  }
  ft_print_auto auto_filtration;
  memset(&auto_filtration, 0, sizeof auto_filtration);
  emulsion->balance->set_frame_auto_filtration(
    emulsion->balance_parameters, roll, frame, recipe, &auto_filtration);
  if(automatic_or_null != NULL) *automatic_or_null = auto_filtration;
  bool was_clamped = false;
  recipe->print_exposure_stops = clamp_symmetric(
    auto_filtration.exposure_stops -
      (float)(clicks.density * FT_PRINT_CLICK_DENSITY / log10(2)),
    MAX_EXPOSURE_STOPS, &was_clamped);
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(emulsion->mode == FT_RENDER_BW) {
      recipe->filtration_cc[channel] = 0;
    } else {
      recipe->filtration_cc[channel] = clamp_symmetric(
        auto_filtration.tint_cc[channel] -
          (float)(colour_clicks[channel] * 100 * FT_PRINT_CLICK_DENSITY),
        MAX_TINT_CC, &was_clamped);
    }
  }
  if(was_clamped_or_null != NULL) *was_clamped_or_null = was_clamped;
  return 0;
}

static double get_white_density_above_base(const ft_recipe* recipe,
                                           uint32_t channel) {
  double range = recipe->highlight_above_base_density[channel];
  double stops_darker = STOPS_THAT_PRINT_A_NEGATIVE_FILLING_THE_RANGE_NORMALLY -
                        recipe->print_exposure_stops;
  if(stops_darker < 0) stops_darker = 0;
  return range + stops_darker *
                   log10(2) *
                   range /
                   recipe->highlight_above_base_density[GREEN_CHANNEL];
}

static ft_print_ends measure_print_ends(const ft_recipe* recipe,
                                        const ft_print_render* render) {
  bool is_slide = recipe->mode == FT_RENDER_SLIDE;
  double ends_srgb[2];
  for(uint32_t end = 0; end < 2; end++) {
    bool is_white = end == 1;
    float transmittance[3];
    float printed[3];
    for(uint32_t channel = 0; channel < 3; channel++) {
      uint32_t from = recipe->mode == FT_RENDER_BW ? GREEN_CHANNEL : channel;
      double density = recipe->base_or_slide_black_density[from];
      if(is_white && is_slide) density = 0;
      if(is_white && is_slide == false) {
        density += get_white_density_above_base(recipe, from);
      }
      transmittance[channel] = (float)pow(10, -density);
    }
    ft_apply_print(render, transmittance, printed, 1);
    ends_srgb[end] = ft_encode_srgb(ft_get_rec2020_luminance(
      (const double[3]){printed[0], printed[1], printed[2]}));
  }
  return (ft_print_ends){ends_srgb[0], ends_srgb[1]};
}

static void move_grey_print(ft_tone tone, const ft_print_ends* ends,
                            float film_to_linear[FT_RENDER_INPUT_SIZE]) {
  for(uint32_t index = 0; index < FT_RENDER_INPUT_SIZE; index++) {
    film_to_linear[index] =
      (float)ft_move_grey_tone(tone, ends, film_to_linear[index]);
  }
}

static void move_colour_print(ft_tone tone, const ft_print_ends* ends,
                              ft_print_render* render) {
  render->kind = FT_PRINT_KIND_FINISH;
  ft_print_finish* finish = &render->compiled.finish;
  if(finish->has_colour_stage == false) ft_fill_colour_cube_unchanged(finish);
  for(uint32_t node = 0; node < FT_FINISH_CUBE_NODES; node++) {
    float* colour = finish->nodes + 3 * node;
    double moved[3];
    ft_move_colour_tone(
      tone, ends, (const double[3]){colour[0], colour[1], colour[2]}, moved);
    for(uint32_t channel = 0; channel < 3; channel++) {
      colour[channel] = (float)moved[channel];
    }
  }
}

static int32_t compile_print_without_tone(const ft_emulsion* emulsion,
                                          const ft_recipe* recipe,
                                          ft_print_render* render,
                                          ft_err* error) {
  if(emulsion->print->compile != NULL) {
    return emulsion->print->compile(emulsion->print_parameters, recipe, render,
                                    error);
  }
  render->kind = FT_PRINT_KIND_RENDER;
  render->compiled.finish.has_colour_stage = false;
  return ft_compile_render(recipe, &render->compiled.render, error);
}

int32_t ft_compile_print(const ft_emulsion* emulsion, const ft_recipe* recipe,
                         ft_tone tone, ft_print_render* render, ft_err* error) {
  if(ft_check_tone(tone, error) != 0) return -1;
  if(compile_print_without_tone(emulsion, recipe, render, error) != 0) {
    return -1;
  }
  if(ft_is_tone_zero(tone)) return 0;
  ft_print_ends ends = measure_print_ends(recipe, render);
  if(recipe->mode == FT_RENDER_BW) {
    move_grey_print(tone, &ends,
                    render->compiled.render.film_to_linear[GREEN_CHANNEL]);
  } else {
    move_colour_print(tone, &ends, render);
  }
  return 0;
}

void ft_borrow_print_tables(const ft_print_render* render,
                            ft_print_tables* tables) {
  bool is_finish = render->kind == FT_PRINT_KIND_FINISH;
  const ft_render* compiled =
    is_finish ? &render->compiled.finish.render : &render->compiled.render;
  tables->is_finish = is_finish;
  tables->has_colour_stage =
    is_finish && render->compiled.finish.has_colour_stage;
  tables->is_black_and_white = compiled->mode == FT_RENDER_BW;
  tables->bw_luminance_weights = compiled->bw_luminance_weights;
  tables->film_to_linear = &compiled->film_to_linear[0][0];
  tables->scanner_to_rec2020 = compiled->scanner_to_rec2020;
  tables->output_curve = &compiled->output_curve[0][0];
  tables->cube_nodes_or_null_without_colour_stage =
    tables->has_colour_stage ? render->compiled.finish.nodes : NULL;
}

void ft_apply_print(const ft_print_render* render, const float* transmittance,
                    float* linear_rec2020, size_t pixel_count) {
  switch(render->kind) {
    case FT_PRINT_KIND_RENDER:
      ft_apply_render(&render->compiled.render, transmittance, linear_rec2020,
                      pixel_count);
      break;
    case FT_PRINT_KIND_FINISH:
      ft_apply_finish(&render->compiled.finish, transmittance, linear_rec2020,
                      pixel_count);
      break;
  }
}
