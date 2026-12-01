/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_SEARCH_H
#define FT_FOCUS_SEARCH_H

#include <stdbool.h>
#include <stdint.h>

#define FT_SEARCH_CROPS_MAX 8
#define FT_SEARCH_IN_FOCUS_SHARE_OF_REFERENCE 0.99
#define FT_SEARCH_TWO_CROP_STOP_MAX_DOF95_FROM_START 0.12
#define FT_SEARCH_FLAT_MAX_SHARE 0.03
#define FT_SEARCH_SCORE_FLOOR 1e-6
#define FT_SEARCH_TWO_CROP_STOP_MIN_SHARE_OF_TYPICAL 0.5

typedef struct ft_focus_search {
  int64_t prior_centre_steps;
  int64_t crop_spacing_steps;
  double dof95_steps;
  double curve_k_model_times_width_ratio;
  bool is_bucket_width_measured;
  double band_reference_score_or_0;
  double typical_in_focus_score_or_0;
  int32_t first_side_plus_or_minus_1;
  int64_t reach_steps;
  uint32_t crop_count;
  int64_t scan_order_offsets_steps[FT_SEARCH_CROPS_MAX];
  double scan_order_scores[FT_SEARCH_CROPS_MAX];
} ft_focus_search;

typedef enum ft_search_outcome {
  FT_SEARCH_NEXT,
  FT_SEARCH_DONE,
  FT_SEARCH_NONE
} ft_search_outcome;

typedef enum ft_search_why {
  FT_SEARCH_WHY_FOUND,
  FT_SEARCH_WHY_SCORE,
  FT_SEARCH_WHY_FLAT,
  FT_SEARCH_WHY_REACH,
  FT_SEARCH_WHY_CROPS
} ft_search_why;

typedef struct ft_search_decision {
  ft_search_outcome outcome;
  int64_t next_crop_offset_steps;
  double focus_peak_steps;
  double in_focus_score_estimate;
  double bracketed_curve_k_or_0;
  ft_search_why why_no_focus;
} ft_search_decision;

double ft_get_focus_width_k(double dof95_steps);

void ft_begin_focus_search(ft_focus_search* search, double dof95_steps,
                           int64_t crop_spacing_steps,
                           int64_t prior_centre_steps, double width_ratio_or_0,
                           double band_reference_score_or_0,
                           int32_t first_side_plus_or_minus_1,
                           int64_t reach_steps);

void ft_set_focus_typical(ft_focus_search* search, double typical_score);

uint32_t ft_get_first_focus_crops(const ft_focus_search* search,
                                  int64_t offsets_steps[2]);

bool ft_add_focus_crop(ft_focus_search* search, int64_t offset_steps,
                       double score);

ft_search_decision ft_decide_focus_search(const ft_focus_search* search);

const char* ft_describe_search_why(ft_search_why why);

bool ft_check_focus_after_scan(const ft_focus_search* search,
                               int64_t window_steps, double window_score,
                               double* peak_steps, double* measured_k,
                               double* top_score);

#endif
