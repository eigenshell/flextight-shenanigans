/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_PROBE_H
#define FT_FOCUS_PROBE_H

#include <stdbool.h>
#include <stdint.h>

#define FT_PROBE_CROPS_MAX 8
#define FT_PROBE_IN_FOCUS_SHARE_OF_REFERENCE 0.99
#define FT_PROBE_FLAT_MAX_SHARE 0.03
#define FT_PROBE_SCORE_FLOOR 1e-6
#define FT_PROBE_SINGLE_PASS_FIRST_CROPS 3
#define FT_PROBE_SINGLE_PASS_CROPS_MAX 6
#define FT_PROBE_SINGLE_PASS_FAR_STEPS 2500
#define FT_PROBE_SINGLE_PASS_FLAT_MAX_SHARE 0.02

typedef struct ft_focus_probe {
  bool is_single_pass;
  int64_t prior_centre_steps;
  int64_t crop_spacing_steps;
  double dof95_steps;
  double curve_k_model_times_width_ratio;
  double band_reference_score_or_0;
  int32_t first_side_plus_or_minus_1;
  int64_t reach_steps;
  uint32_t crop_count;
  int64_t scan_order_offsets_steps[FT_PROBE_CROPS_MAX];
  double scan_order_scores[FT_PROBE_CROPS_MAX];
} ft_focus_probe;

typedef enum ft_probe_outcome {
  FT_PROBE_NEXT,
  FT_PROBE_DONE,
  FT_PROBE_NONE
} ft_probe_outcome;

typedef enum ft_probe_why {
  FT_PROBE_WHY_FOUND,
  FT_PROBE_WHY_SCORE,
  FT_PROBE_WHY_FLAT,
  FT_PROBE_WHY_REACH,
  FT_PROBE_WHY_CROPS,
  FT_PROBE_WHY_FAR
} ft_probe_why;

typedef struct ft_focus_verdict {
  ft_probe_outcome outcome;
  int64_t next_crop_offset_steps;
  double focus_peak_steps;
  double in_focus_score_estimate;
  double bracketed_curve_k_or_0;
  double curve_k;
  ft_probe_why why_no_focus;
} ft_focus_verdict;

double ft_get_focus_width_k(double dof95_steps);

void ft_begin_focus_probe(ft_focus_probe* probe, double dof95_steps,
                          int64_t crop_spacing_steps,
                          int64_t prior_centre_steps, double width_ratio_or_0,
                          double band_reference_score_or_0,
                          int32_t first_side_plus_or_minus_1,
                          int64_t reach_steps);

uint32_t ft_get_first_focus_crops(const ft_focus_probe* probe,
                                  int64_t offsets_steps[2]);

void ft_begin_single_pass_focus_probe(ft_focus_probe* probe, double dof95_steps,
                                      int64_t crop_spacing_steps,
                                      int64_t prior_centre_steps,
                                      double width_ratio_or_0,
                                      int64_t reach_steps);

void ft_get_first_single_pass_focus_crops(
  const ft_focus_probe* probe,
  int64_t offsets_steps[FT_PROBE_SINGLE_PASS_FIRST_CROPS]);

bool ft_add_focus_crop(ft_focus_probe* probe, int64_t offset_steps,
                       double score);

ft_focus_verdict ft_judge_focus_probe(const ft_focus_probe* probe);

const char* ft_describe_probe_why(ft_probe_why why);

double ft_get_probe_curve_score(double peak_steps, double top_score,
                                double curve_k, double offset_steps);

#endif
