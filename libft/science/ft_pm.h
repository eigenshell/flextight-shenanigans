/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_PM_H
#define FT_PM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_print.h"

extern const ft_film_module ft_film_module_classic;
extern const ft_film_module ft_film_module_stock;

typedef struct ft_stock_film_parameters {
  float green_range_density;
  bool has_fixed_ratio;
  float range_ratio_to_green[3];
} ft_stock_film_parameters;

extern const ft_balance_module ft_balance_module_classic;
extern const ft_balance_module ft_balance_module_frontier;

typedef struct ft_frontier_parameters {
  double aim_print_density;
  double density_correction_share;
  double colour_correction_share;
  double max_colour_correction_density;
  double max_channel_deviation_density;
  double short_roll_aim_colour[3];
  uint32_t min_frames_for_roll_colour;
} ft_frontier_parameters;

extern const ft_print_module ft_print_module_classic;

typedef struct ft_paper_parameters {
  float grade;
  float paper_black;
  float paper_white;
} ft_paper_parameters;

extern const ft_print_module ft_print_module_finish;

typedef enum ft_finish_band_hue {
  FT_FINISH_BAND_RED,
  FT_FINISH_BAND_SKIN,
  FT_FINISH_BAND_YELLOW,
  FT_FINISH_BAND_GREEN,
  FT_FINISH_BAND_CYAN,
  FT_FINISH_BAND_SKY,
  FT_FINISH_BAND_BLUE,
  FT_FINISH_BAND_PURPLE,
  FT_FINISH_BANDS
} ft_finish_band_hue;

typedef struct ft_finish_band {
  float chroma_factor;
  float hue_turn_degrees;
} ft_finish_band;

typedef struct ft_finish_tint {
  float target_hue_degrees;
  float oklab_chroma_amount;
} ft_finish_tint;

typedef struct ft_finish_parameters {
  float contrast_factor;
  float channel_contrast_factor[3];
  float shadow_hardness_factor;
  float highlight_hardness_factor;
  float paper_black_density;
  float paper_white_density;
  float cast_shift[3];
  float saturation_factor;
  ft_finish_band bands[FT_FINISH_BANDS];
  ft_finish_tint shadow_tint;
  ft_finish_tint highlight_tint;
  ft_finish_tint bw_paper_tone;
} ft_finish_parameters;

#define FT_FINISH_MIN_CHROMA_RATIO 0.55
#define FT_FINISH_MAX_CHROMA_RATIO 1.55
#define FT_FINISH_MAX_HUE_TURN_DEGREES 12.0
#define FT_FINISH_MAX_SKIN_HUE_TURN_DEGREES 7.0

void ft_guard_finish(const ft_finish_parameters* finish, ft_render_mode mode,
                     ft_finish_parameters* guarded);

extern const ft_finish_parameters ft_finish_neutral;

void ft_apply_finish(const ft_print_finish* finish, const float* transmittance,
                     float* linear_rec2020, size_t pixel_count);

void ft_apply_finish_colour(const ft_finish_parameters* finish,
                            ft_render_mode mode, const double linear_rec2020[3],
                            double coloured_rec2020[3]);

void ft_interpolate_cube_tetrahedral(const ft_cube* cube,
                                     const float rgb_node_position[3],
                                     float out[3]);

typedef struct ft_output_matrix_parameters {
  float scanner_to_rec2020[9];
} ft_output_matrix_parameters;

extern const ft_output_module ft_output_module_classic;

double ft_sort_and_get_print_median(double* values, uint32_t count_at_least_1);

#endif
