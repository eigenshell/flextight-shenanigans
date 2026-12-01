/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_search.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define LN_ONE_OVER_0_95 0.05129329438755058
#define MIN_STEPS_AHEAD 1.0
#define MAX_STEPS_AHEAD 2.0

double ft_get_focus_width_k(double dof95_steps) {
  double half = dof95_steps / 2;
  return half > 0 ? LN_ONE_OVER_0_95 / (half * half) : 0;
}

void ft_begin_focus_search(ft_focus_search* search, double dof95_steps,
                           int64_t step_steps, int64_t centre_steps,
                           double width_ratio, double reference_score,
                           int32_t lean, int64_t reach_steps) {
  search->prior_centre_steps = centre_steps;
  search->crop_spacing_steps = step_steps > 0 ? step_steps : 1;
  search->dof95_steps = dof95_steps;
  search->is_bucket_width_measured = width_ratio > 0 && isfinite(width_ratio);
  search->curve_k_model_times_width_ratio =
    ft_get_focus_width_k(dof95_steps) *
    (search->is_bucket_width_measured ? width_ratio : 1.0);
  search->band_reference_score_or_0 =
    reference_score > 0 && isfinite(reference_score) ? reference_score : 0;
  search->typical_in_focus_score_or_0 = 0;
  search->first_side_plus_or_minus_1 = lean < 0 ? -1 : 1;
  search->reach_steps = reach_steps;
  search->crop_count = 0;
}

void ft_set_focus_typical(ft_focus_search* search, double typical_score) {
  search->typical_in_focus_score_or_0 =
    typical_score > 0 && isfinite(typical_score) ? typical_score : 0;
}

uint32_t ft_get_first_focus_crops(const ft_focus_search* search,
                                  int64_t offsets_steps[2]) {
  if(search->band_reference_score_or_0 > 0) {
    offsets_steps[0] = search->prior_centre_steps;
    return 1;
  }
  offsets_steps[0] = search->prior_centre_steps - search->crop_spacing_steps;
  offsets_steps[1] = search->prior_centre_steps + search->crop_spacing_steps;
  return 2;
}

bool ft_add_focus_crop(ft_focus_search* search, int64_t offset_steps,
                       double score) {
  if(search->crop_count >= FT_SEARCH_CROPS_MAX) return false;
  search->scan_order_offsets_steps[search->crop_count] = offset_steps;
  search->scan_order_scores[search->crop_count] = score;
  search->crop_count++;
  return true;
}

const char* ft_describe_search_why(ft_search_why why) {
  switch(why) {
    case FT_SEARCH_WHY_FOUND:
      return "";
    case FT_SEARCH_WHY_SCORE:
      return "a crop has no usable score";
    case FT_SEARCH_WHY_FLAT:
      return "flat response: no texture to focus on";
    case FT_SEARCH_WHY_REACH:
      return "no peak inside the reach";
    case FT_SEARCH_WHY_CROPS:
      return "no peak within the crops a search may take";
  }
  return "";
}

static void insertion_sort_crops_by_offset(const int64_t* in_offsets,
                                           const double* in_scores,
                                           uint32_t count, int64_t* offsets,
                                           double* scores) {
  for(uint32_t i = 0; i < count; i++) {
    uint32_t at = i;
    while(at > 0 && offsets[at - 1] > in_offsets[i]) {
      offsets[at] = offsets[at - 1];
      scores[at] = scores[at - 1];
      at--;
    }
    offsets[at] = in_offsets[i];
    scores[at] = in_scores[i];
  }
}

static bool fit_concave_log_parabola(const double x_ascending[3],
                                     const double y_positive[3], double* peak_x,
                                     double* top_y,
                                     double* k_curvature_of_ln_y) {
  const double* x = x_ascending;
  double l0 = log(y_positive[0]);
  double l1 = log(y_positive[1]);
  double l2 = log(y_positive[2]);
  double slope_low = (l1 - l0) / (x[1] - x[0]);
  double slope_high = (l2 - l1) / (x[2] - x[1]);
  double change_of_slope = (slope_high - slope_low) / (x[2] - x[0]);
  if(!(change_of_slope < 0)) return false;
  double p = (x[0] + x[1]) / 2 - slope_low / (2 * change_of_slope);
  *peak_x = p;
  *k_curvature_of_ln_y = -change_of_slope;
  *top_y = exp(
    l0 + slope_low * (p - x[0]) + change_of_slope * (p - x[0]) * (p - x[1]));
  return true;
}

static double estimate_peak_from_two_crops(double lower, double score_lower,
                                           double higher, double score_higher,
                                           double k) {
  return (lower + higher) / 2 +
         log(score_higher / score_lower) / (2 * k * (higher - lower));
}

static double get_distance_from_peak(double top_score, double score, double k) {
  if(score >= top_score) return 0;
  return sqrt(log(top_score / score) / k);
}

static int64_t absolute_steps(int64_t steps) {
  return steps < 0 ? -steps : steps;
}

static bool is_scanned(const int64_t* offsets, uint32_t count, int64_t offset) {
  for(uint32_t i = 0; i < count; i++) {
    if(offsets[i] == offset) return true;
  }
  return false;
}

static ft_search_decision decide_next_crop_or_none(
  const ft_focus_search* search, int64_t offset) {
  ft_search_decision decision = {0};
  if(search->crop_count >= FT_SEARCH_CROPS_MAX) {
    decision.outcome = FT_SEARCH_NONE;
    decision.why_no_focus = FT_SEARCH_WHY_CROPS;
    return decision;
  }
  if(offset > search->reach_steps || offset < -search->reach_steps) {
    decision.outcome = FT_SEARCH_NONE;
    decision.why_no_focus = FT_SEARCH_WHY_REACH;
    return decision;
  }
  decision.outcome = FT_SEARCH_NEXT;
  decision.next_crop_offset_steps = offset;
  return decision;
}

static double find_peak_both_crops_agree_on(const int64_t offsets[2],
                                            const double distances[2],
                                            double* gap) {
  double first[2] = {(double)offsets[0] - distances[0],
                     (double)offsets[0] + distances[0]};
  double second[2] = {(double)offsets[1] - distances[1],
                      (double)offsets[1] + distances[1]};
  double best_gap = INFINITY, peak = 0;
  for(int i = 0; i < 2; i++) {
    for(int j = 0; j < 2; j++) {
      double candidate_gap = fabs(first[i] - second[j]);
      if(candidate_gap < best_gap) {
        best_gap = candidate_gap;
        peak = (first[i] + second[j]) / 2;
      }
    }
  }
  *gap = best_gap;
  return peak;
}

static bool has_decided_by_reference_rule3(const ft_focus_search* search,
                                           const int64_t* offsets,
                                           const double* scores, uint32_t count,
                                           ft_search_decision* decision) {
  double reference = search->band_reference_score_or_0;
  double k = search->curve_k_model_times_width_ratio;
  uint32_t best = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[best]) best = i;
  }
  if(scores[best] >= FT_SEARCH_IN_FOCUS_SHARE_OF_REFERENCE * reference) {
    decision->outcome = FT_SEARCH_DONE;
    decision->focus_peak_steps = (double)offsets[best];
    decision->in_focus_score_estimate = reference;
    return true;
  }
  if(count == 1) {
    double distance_from_shortfall =
      get_distance_from_peak(reference, scores[0], k);
    double most = 2.0 * (double)search->crop_spacing_steps;
    if(distance_from_shortfall > most) distance_from_shortfall = most;
    int32_t guessed_side = search->first_side_plus_or_minus_1;
    *decision = decide_next_crop_or_none(
      search,
      offsets[0] + guessed_side * (int64_t)round(distance_from_shortfall));
    return true;
  }
  if(count == 2) {
    double distances[2] = {get_distance_from_peak(reference, scores[0], k),
                           get_distance_from_peak(reference, scores[1], k)};
    double best_gap;
    double peak = find_peak_both_crops_agree_on(offsets, distances, &best_gap);
    int64_t next = (int64_t)round(peak);
    bool is_near_crop =
      absolute_steps(next - offsets[0]) < search->crop_spacing_steps / 4 ||
      absolute_steps(next - offsets[1]) < search->crop_spacing_steps / 4;
    if(best_gap <= search->dof95_steps / 2 && is_near_crop == false) {
      *decision = decide_next_crop_or_none(search, next);
      return true;
    }
  }
  return false;
}

static void floor_scores_to_keep_logs_finite(double* scores, uint32_t count) {
  for(uint32_t i = 0; i < count; i++) {
    if(scores[i] < FT_SEARCH_SCORE_FLOOR) scores[i] = FT_SEARCH_SCORE_FLOOR;
  }
}

ft_search_decision ft_decide_focus_search(const ft_focus_search* search) {
  ft_search_decision decision = {0};
  uint32_t count = search->crop_count;
  int64_t offsets[FT_SEARCH_CROPS_MAX];
  double scores[FT_SEARCH_CROPS_MAX];
  decision.outcome = FT_SEARCH_NONE;
  decision.why_no_focus = FT_SEARCH_WHY_SCORE;
  if(count == 0) return decision;
  for(uint32_t i = 0; i < count; i++) {
    if(!(search->scan_order_scores[i] >= 0) ||
       isfinite(search->scan_order_scores[i]) == false) {
      return decision;
    }
  }
  insertion_sort_crops_by_offset(search->scan_order_offsets_steps,
                                 search->scan_order_scores, count, offsets,
                                 scores);
  floor_scores_to_keep_logs_finite(scores, count);
  if(search->band_reference_score_or_0 > 0 &&
     has_decided_by_reference_rule3(search, offsets, scores, count,
                                    &decision)) {
    return decision;
  }
  int64_t step = search->crop_spacing_steps;
  if(count == 1) {
    int64_t low = search->prior_centre_steps - step;
    int64_t high = search->prior_centre_steps + step;
    int64_t other_side = is_scanned(offsets, 1, low) ? high : low;
    return decide_next_crop_or_none(search, other_side);
  }
  uint32_t top = 0, bottom = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[top]) top = i;
    if(scores[i] < scores[bottom]) bottom = i;
  }
  bool is_every_crop_at_the_floor = scores[top] <= FT_SEARCH_SCORE_FLOOR;
  if(is_every_crop_at_the_floor) {
    decision.why_no_focus = FT_SEARCH_WHY_FLAT;
    return decision;
  }
  double span = (double)(offsets[count - 1] - offsets[0]);
  bool is_flat_over_a_wide_span_rule_4f =
    count >= 3 &&
    span >= 2 * search->dof95_steps &&
    (scores[top] - scores[bottom]) / scores[top] < FT_SEARCH_FLAT_MAX_SHARE;
  if(is_flat_over_a_wide_span_rule_4f) {
    decision.why_no_focus = FT_SEARCH_WHY_FLAT;
    return decision;
  }
  bool is_bracketed_rule_4d = top > 0 && top < count - 1;
  if(is_bracketed_rule_4d) {
    double x[3], y[3], peak, top_score, k;
    for(int i = 0; i < 3; i++) {
      x[i] = (double)offsets[top - 1 + i];
      y[i] = scores[top - 1 + i];
    }
    decision.outcome = FT_SEARCH_DONE;
    decision.why_no_focus = FT_SEARCH_WHY_FOUND;
    if(fit_concave_log_parabola(x, y, &peak, &top_score, &k)) {
      decision.focus_peak_steps = peak;
      decision.in_focus_score_estimate = top_score;
      decision.bracketed_curve_k_or_0 = k;
    } else {
      decision.focus_peak_steps = x[1];
      decision.in_focus_score_estimate = y[1];
    }
    return decision;
  }
  uint32_t end_neighbour_rule_4b = top == 0 ? 1 : count - 2;
  uint32_t low = top < end_neighbour_rule_4b ? top : end_neighbour_rule_4b;
  uint32_t high = top < end_neighbour_rule_4b ? end_neighbour_rule_4b : top;
  double peak = estimate_peak_from_two_crops(
    (double)offsets[low], scores[low], (double)offsets[high], scores[high],
    search->curve_k_model_times_width_ratio);
  if(count == 2) {
    double stop_limit_steps =
      search->is_bucket_width_measured
        ? (double)step / 2
        : FT_SEARCH_TWO_CROP_STOP_MAX_DOF95_FROM_START * search->dof95_steps;
    bool is_near_focus_rule_4c =
      search->typical_in_focus_score_or_0 > 0 &&
      scores[top] >= FT_SEARCH_TWO_CROP_STOP_MIN_SHARE_OF_TYPICAL *
                       search->typical_in_focus_score_or_0;
    if(is_near_focus_rule_4c &&
       fabs(peak - (double)search->prior_centre_steps) <= stop_limit_steps) {
      double from_top = (double)offsets[top] - peak;
      decision.outcome = FT_SEARCH_DONE;
      decision.why_no_focus = FT_SEARCH_WHY_FOUND;
      decision.focus_peak_steps = peak;
      decision.in_focus_score_estimate =
        scores[top] *
        exp(search->curve_k_model_times_width_ratio * from_top * from_top);
      return decision;
    }
  }
  int32_t side = top == count - 1 ? 1 : -1;
  double ahead_rule_4e = side * (peak - (double)offsets[top]);
  if(ahead_rule_4e < MIN_STEPS_AHEAD * (double)step) {
    ahead_rule_4e = MIN_STEPS_AHEAD * (double)step;
  }
  if(ahead_rule_4e > MAX_STEPS_AHEAD * (double)step) {
    ahead_rule_4e = MAX_STEPS_AHEAD * (double)step;
  }
  int64_t next = offsets[top] + side * (int64_t)round(ahead_rule_4e);
  while(is_scanned(offsets, count, next)) next += side * step;
  return decide_next_crop_or_none(search, next);
}

static uint32_t get_first_of_three_around(uint32_t at, uint32_t count) {
  if(at == 0) return 0;
  if(at == count - 1) return count - 3;
  return at - 1;
}

bool ft_check_focus_after_scan(const ft_focus_search* search,
                               int64_t window_steps, double window_score,
                               double* peak_steps, double* measured_k,
                               double* top_score) {
  int64_t offsets[FT_SEARCH_CROPS_MAX + 1];
  double scores[FT_SEARCH_CROPS_MAX + 1];
  int64_t in_offsets[FT_SEARCH_CROPS_MAX + 1];
  double in_scores[FT_SEARCH_CROPS_MAX + 1];
  uint32_t count = 0;
  if(!(window_score > 0) || isfinite(window_score) == false) return false;
  for(uint32_t i = 0; i < search->crop_count; i++) {
    double score = search->scan_order_scores[i];
    bool is_replaced_by_the_window =
      search->scan_order_offsets_steps[i] == window_steps;
    if(score > 0 && isfinite(score) && is_replaced_by_the_window == false) {
      in_offsets[count] = search->scan_order_offsets_steps[i];
      in_scores[count] = score;
      count++;
    }
  }
  in_offsets[count] = window_steps;
  in_scores[count] = window_score;
  count++;
  if(count < 3) return false;
  insertion_sort_crops_by_offset(in_offsets, in_scores, count, offsets, scores);
  uint32_t at = 0;
  while(offsets[at] != window_steps) at++;
  uint32_t first = get_first_of_three_around(at, count);
  double x[3], y[3], peak, top, k;
  for(int i = 0; i < 3; i++) {
    x[i] = (double)offsets[first + i];
    y[i] = scores[first + i];
  }
  if(fit_concave_log_parabola(x, y, &peak, &top, &k) == false) return false;
  *peak_steps = peak;
  *measured_k = k;
  *top_score = top;
  return true;
}
