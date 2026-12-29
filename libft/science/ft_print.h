/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PRINT_H
#define FT_PRINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_image.h"
#include "ft_render.h"
#include "ft_render_auto.h"
#include "ft_tone.h"

#define FT_PRINT_CLICK_DENSITY (0.025 / 3)
#define FT_PRINT_CLICKS_MAX 297
#define FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS 512

typedef struct ft_cmyd {
  int32_t cyan;
  int32_t magenta;
  int32_t yellow;
  int32_t density;
} ft_cmyd;

typedef struct ft_own_range {
  float density_above_base[3];
  ft_range_status status[3];
} ft_own_range;

typedef struct ft_print_frame {
  ft_own_range own_auto_range;
  double mean_green_referenced_density_above_base[3];
} ft_print_frame;

typedef struct ft_print_roll {
  ft_render_mode mode;
  float base_or_slide_black_density[3];
  bool has_roll_range;
  float roll_range_density[3];
  double balance_reference_density;
  double balance_reference_colour[3];
} ft_print_roll;

typedef struct ft_print_auto {
  float exposure_stops;
  float tint_cc[3];
} ft_print_auto;

typedef struct ft_film_module {
  const char* name;
  int32_t (*measure_roll_range)(const void* parameters,
                                const ft_print_frame* frames,
                                uint32_t frame_count, ft_print_roll* roll,
                                ft_err* error);
  int32_t (*set_recipe_range)(const void* parameters, const ft_print_roll* roll,
                              const ft_print_frame* frame, ft_recipe* recipe,
                              ft_err* error);
} ft_film_module;

typedef struct ft_balance_module {
  const char* name;
  int32_t (*measure_frame_means)(const void* parameters,
                                 const ft_recipe* recipe, const ft_image* image,
                                 ft_print_frame* frame, ft_err* error);
  int32_t (*measure_roll_references)(const void* parameters,
                                     const ft_print_frame* frames,
                                     uint32_t frame_count, ft_print_roll* roll,
                                     ft_err* error);
  void (*set_frame_auto_filtration)(const void* parameters,
                                    const ft_print_roll* roll,
                                    const ft_print_frame* frame,
                                    const ft_recipe* recipe,
                                    ft_print_auto* automatic);
} ft_balance_module;

typedef struct ft_print_render ft_print_render;

ft_print_render* ft_new_print_render(void);

void ft_free_print_render(ft_print_render* render);

typedef struct ft_print_tables {
  uint32_t is_finish;
  uint32_t has_colour_stage;
  uint32_t is_black_and_white;
  const float* bw_luminance_weights;
  const float* film_to_linear;
  const float* scanner_to_rec2020;
  const float* output_curve;
  const float* cube_nodes_or_null_without_colour_stage;
} ft_print_tables;

void ft_borrow_print_tables(const ft_print_render* render,
                            ft_print_tables* tables);

typedef struct ft_print_module {
  const char* name;
  void (*set_recipe_paper)(const void* parameters, ft_recipe* recipe);
  int32_t (*compile)(const void* parameters, const ft_recipe* recipe,
                     ft_print_render* render, ft_err* error);
} ft_print_module;

typedef struct ft_output_module {
  const char* name;
  void (*set_recipe_matrix)(const void* parameters, ft_recipe* recipe);
} ft_output_module;

typedef struct ft_emulsion {
  const char* id;
  const char* display_name;
  ft_render_mode mode;
  const ft_film_module* film;
  const void* film_parameters;
  const ft_balance_module* balance;
  const void* balance_parameters;
  const ft_print_module* print;
  const void* print_parameters;
  const ft_output_module* output;
  const void* output_parameters;
  const char* paper;
} ft_emulsion;

typedef struct ft_cube {
  int32_t nodes_per_axis;
  const float* nodes;
} ft_cube;

int32_t ft_measure_print_roll(const ft_emulsion* emulsion,
                              const float base_or_slide_black_density[3],
                              const ft_image* const* stats_proxies,
                              uint32_t frame_count, ft_print_frame* frames_out,
                              ft_print_roll* roll, ft_err* error);

int32_t ft_check_print_clicks(const ft_emulsion* emulsion, ft_cmyd clicks,
                              ft_err* error);

int32_t ft_make_print_recipe(const ft_emulsion* emulsion,
                             const ft_print_roll* roll,
                             const ft_print_frame* frame, ft_cmyd clicks,
                             ft_recipe* recipe,
                             ft_print_auto* automatic_or_null,
                             bool* was_clamped_or_null, ft_err* error);

int32_t ft_compile_print(const ft_emulsion* emulsion, const ft_recipe* recipe,
                         ft_tone tone, ft_print_render* render, ft_err* error);

void ft_apply_print(const ft_print_render* render, const float* transmittance,
                    float* linear_rec2020, size_t pixel_count);

void ft_get_print_proxy_size(uint32_t width, uint32_t height,
                             uint32_t* proxy_width, uint32_t* proxy_height);

#endif
