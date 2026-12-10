/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <string.h>

#include "ft_pm.h"
#include "ft_render_auto.h"

static int32_t set_frame_own_range(const void* parameters,
                                   const ft_print_roll* roll,
                                   const ft_print_frame* frame,
                                   ft_recipe* recipe, ft_err* error) {
  (void)parameters;
  if(roll->mode == FT_RENDER_SLIDE) return 0;
  const ft_own_range* own = &frame->own_auto_range;
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(own->status[channel] != FT_RANGE_MEASURED) {
      return ft_fail_unmeasured_range(channel, own->status[channel], error);
    }
  }
  memcpy(recipe->highlight_above_base_density, own->density_above_base,
         sizeof recipe->highlight_above_base_density);
  return 0;
}

const ft_film_module ft_film_module_classic = {
  .name = "classic",
  .measure_roll_range = NULL,
  .set_recipe_range = set_frame_own_range};

static void set_auto_exposure_and_no_tint(const void* parameters,
                                          const ft_print_roll* roll,
                                          const ft_print_frame* frame,
                                          const ft_recipe* recipe,
                                          ft_print_auto* automatic) {
  (void)parameters;
  (void)roll;
  (void)frame;
  memset(automatic, 0, sizeof *automatic);
  if(recipe->mode != FT_RENDER_SLIDE) {
    automatic->exposure_stops = ft_estimate_auto_exposure(recipe);
  }
}

const ft_balance_module ft_balance_module_classic = {
  .name = "classic",
  .measure_frame_means = NULL,
  .measure_roll_references = NULL,
  .set_frame_auto_filtration = set_auto_exposure_and_no_tint};

static void set_paper(const void* parameters, ft_recipe* recipe) {
  const ft_paper_parameters* paper = parameters;
  if(paper == NULL) return;
  recipe->paper_grade = paper->grade;
  recipe->paper_black_density = paper->paper_black;
  recipe->paper_white_density = paper->paper_white;
}

const ft_print_module ft_print_module_classic = {
  .name = "classic", .set_recipe_paper = set_paper, .compile = NULL};

static void set_matrix(const void* parameters, ft_recipe* recipe) {
  const ft_output_matrix_parameters* output = parameters;
  if(output != NULL) {
    memcpy(recipe->scanner_to_rec2020, output->scanner_to_rec2020,
           sizeof recipe->scanner_to_rec2020);
  }
}

const ft_output_module ft_output_module_classic = {
  .name = "classic", .set_recipe_matrix = set_matrix};
