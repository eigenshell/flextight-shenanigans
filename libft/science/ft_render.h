/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_RENDER_H
#define FT_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

typedef enum ft_render_mode {
  FT_RENDER_NEGATIVE,
  FT_RENDER_SLIDE,
  FT_RENDER_BW
} ft_render_mode;

#define FT_RENDER_MAX_TRANSMITTANCE 1.26f

typedef struct ft_recipe {
  ft_render_mode mode;
  float base_or_slide_black_density[3];
  float highlight_above_base_density[3];
  float print_exposure_stops;
  float filtration_cc[3];
  float paper_grade;
  float paper_black_density;
  float paper_white_density;
  float bw_luminance_weights[3];
  float scanner_to_rec2020[9];
} ft_recipe;

void ft_init_recipe(ft_recipe* recipe, ft_render_mode mode);

int32_t ft_validate_recipe(const ft_recipe* recipe, ft_err* error);

void ft_set_recipe_base(ft_recipe* recipe, const float density[3]);

#define FT_RENDER_INPUT_SHIFT 13
#define FT_RENDER_INPUT_FIRST_KEY 114725u
#define FT_RENDER_INPUT_SIZE 15591
#define FT_RENDER_OUTPUT_CURVE_SIZE 16384

/* A compiled recipe. ~380 KB: keep it static or on the heap, not on a
 * (wasm) stack. */
typedef struct ft_render {
  ft_render_mode mode;
  float bw_luminance_weights[3];
  float film_to_linear[3][FT_RENDER_INPUT_SIZE];
  float scanner_to_rec2020[9];
  float output_curve[3][FT_RENDER_OUTPUT_CURVE_SIZE];
} ft_render;

float ft_get_render_input_node_transmittance(uint32_t node_index);

int32_t ft_compile_render(const ft_recipe* recipe, ft_render* render,
                          ft_err* error);

void ft_compile_render_except_input_tables(const ft_recipe* valid_recipe,
                                           ft_render* render);

void ft_apply_render(const ft_render* render, const float* transmittance,
                     float* linear_rec2020, size_t pixel_count);

void ft_render_pixel_directly(const ft_recipe* valid_recipe,
                              const float transmittance[3],
                              float linear_rec2020[3]);

double ft_get_print_position(const ft_recipe* recipe, uint32_t channel,
                             double clamped_transmittance);

#endif
