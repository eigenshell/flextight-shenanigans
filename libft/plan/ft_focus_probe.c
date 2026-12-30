/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_probe.h"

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

void ft_begin_focus_probe(ft_focus_probe* probe, double dof95_steps,
                          int64_t step_steps, int64_t centre_steps,
                          double width_ratio, double reference_score,
                          int32_t lean, int64_t reach_steps) {
  bool is_bucket_width_measured = width_ratio > 0 && isfinite(width_ratio);
  probe->is_single_pass = false;
  probe->prior_centre_steps = centre_steps;
  probe->crop_spacing_steps = step_steps > 0 ? step_steps : 1;
  probe->dof95_steps = dof95_steps;
  probe->curve_k_model_times_width_ratio =
    ft_get_focus_width_k(dof95_steps) *
    (is_bucket_width_measured ? width_ratio : 1.0);
  probe->band_reference_score_or_0 =
    reference_score > 0 && isfinite(reference_score) ? reference_score : 0;
  probe->first_side_plus_or_minus_1 = lean < 0 ? -1 : 1;
  probe->reach_steps = reach_steps;
  probe->crop_count = 0;
}

uint32_t ft_get_first_focus_crops(const ft_focus_probe* probe,
                                  int64_t offsets_steps[2]) {
  if(probe->band_reference_score_or_0 > 0) {
    offsets_steps[0] = probe->prior_centre_steps;
    return 1;
  }
  offsets_steps[0] = probe->prior_centre_steps - probe->crop_spacing_steps;
  offsets_steps[1] = probe->prior_centre_steps + probe->crop_spacing_steps;
  return 2;
}

void ft_begin_single_pass_focus_probe(ft_focus_probe* probe, double dof95_steps,
                                      int64_t step_steps, int64_t centre_steps,
                                      double width_ratio, int64_t reach_steps) {
  ft_begin_focus_probe(probe, dof95_steps, step_steps, centre_steps,
                       width_ratio, 0, 1, reach_steps);
  probe->is_single_pass = true;
}

void ft_get_first_single_pass_focus_crops(
  const ft_focus_probe* probe,
  int64_t offsets_steps[FT_PROBE_SINGLE_PASS_FIRST_CROPS]) {
  for(int32_t k = 0; k < FT_PROBE_SINGLE_PASS_FIRST_CROPS; k++) {
    int32_t spacings_above_the_centre =
      FT_PROBE_SINGLE_PASS_FIRST_CROPS / 2 - k;
    offsets_steps[k] = probe->prior_centre_steps +
                       spacings_above_the_centre * probe->crop_spacing_steps;
  }
}

bool ft_add_focus_crop(ft_focus_probe* probe, int64_t offset_steps,
                       double score) {
  if(probe->crop_count >= FT_PROBE_CROPS_MAX) return false;
  probe->scan_order_offsets_steps[probe->crop_count] = offset_steps;
  probe->scan_order_scores[probe->crop_count] = score;
  probe->crop_count++;
  return true;
}

const char* ft_describe_probe_why(ft_probe_why why) {
  switch(why) {
    case FT_PROBE_WHY_FOUND:
      return "";
    case FT_PROBE_WHY_SCORE:
      return "unable to determine focus, a crop could not be measured.";
    case FT_PROBE_WHY_FLAT:
      return "unable to determine focus, no suitable texture found.";
    case FT_PROBE_WHY_REACH:
      return "unable to determine focus, the sharpest place is out of reach.";
    case FT_PROBE_WHY_CROPS:
      return "unable to determine focus, no sharpest place within the crops "
             "a probe may take.";
    case FT_PROBE_WHY_FAR:
      return "unable to determine focus, the sharpest place is too far from "
             "the expected focus.";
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

static ft_focus_verdict decide_next_crop_or_none(const ft_focus_probe* probe,
                                                 int64_t offset) {
  ft_focus_verdict verdict = {0};
  if(probe->crop_count >= FT_PROBE_CROPS_MAX) {
    verdict.outcome = FT_PROBE_NONE;
    verdict.why_no_focus = FT_PROBE_WHY_CROPS;
    return verdict;
  }
  if(offset > probe->reach_steps || offset < -probe->reach_steps) {
    verdict.outcome = FT_PROBE_NONE;
    verdict.why_no_focus = FT_PROBE_WHY_REACH;
    return verdict;
  }
  verdict.outcome = FT_PROBE_NEXT;
  verdict.next_crop_offset_steps = offset;
  return verdict;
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

static bool has_decided_by_reference_rule3(const ft_focus_probe* probe,
                                           const int64_t* offsets,
                                           const double* scores, uint32_t count,
                                           ft_focus_verdict* verdict) {
  double reference = probe->band_reference_score_or_0;
  double k = probe->curve_k_model_times_width_ratio;
  uint32_t best = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[best]) best = i;
  }
  if(scores[best] >= FT_PROBE_IN_FOCUS_SHARE_OF_REFERENCE * reference) {
    verdict->outcome = FT_PROBE_DONE;
    verdict->focus_peak_steps = (double)offsets[best];
    verdict->in_focus_score_estimate = reference;
    verdict->curve_k = k;
    return true;
  }
  if(count == 1) {
    double distance_from_shortfall =
      get_distance_from_peak(reference, scores[0], k);
    double most = 2.0 * (double)probe->crop_spacing_steps;
    if(distance_from_shortfall > most) distance_from_shortfall = most;
    int32_t guessed_side = probe->first_side_plus_or_minus_1;
    *verdict = decide_next_crop_or_none(
      probe,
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
      absolute_steps(next - offsets[0]) < probe->crop_spacing_steps / 4 ||
      absolute_steps(next - offsets[1]) < probe->crop_spacing_steps / 4;
    if(best_gap <= probe->dof95_steps / 2 && is_near_crop == false) {
      *verdict = decide_next_crop_or_none(probe, next);
      return true;
    }
  }
  return false;
}

static void floor_scores_to_keep_logs_finite(double* scores, uint32_t count) {
  for(uint32_t i = 0; i < count; i++) {
    if(scores[i] < FT_PROBE_SCORE_FLOOR) scores[i] = FT_PROBE_SCORE_FLOOR;
  }
}

static ft_focus_verdict say_no_focus(ft_probe_why why) {
  ft_focus_verdict verdict = {0};
  verdict.outcome = FT_PROBE_NONE;
  verdict.why_no_focus = why;
  return verdict;
}

static ft_focus_verdict judge_single_pass(const ft_focus_probe* probe,
                                          const int64_t* offsets,
                                          const double* scores,
                                          uint32_t count) {
  int64_t first[FT_PROBE_SINGLE_PASS_FIRST_CROPS];
  ft_get_first_single_pass_focus_crops(probe, first);
  for(uint32_t i = 0; i < FT_PROBE_SINGLE_PASS_FIRST_CROPS; i++) {
    if(is_scanned(offsets, count, first[i]) == false &&
       count < FT_PROBE_SINGLE_PASS_FIRST_CROPS) {
      return decide_next_crop_or_none(probe, first[i]);
    }
  }
  uint32_t top = 0, bottom = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[top]) top = i;
    if(scores[i] < scores[bottom]) bottom = i;
  }
  if((scores[top] - scores[bottom]) / scores[top] <
     FT_PROBE_SINGLE_PASS_FLAT_MAX_SHARE) {
    return say_no_focus(FT_PROBE_WHY_FLAT);
  }
  bool is_top_at_an_end = top == 0 || top == count - 1;
  if(is_top_at_an_end) {
    if(count >= FT_PROBE_SINGLE_PASS_CROPS_MAX)
      return say_no_focus(FT_PROBE_WHY_CROPS);
    int32_t side = top == 0 ? -1 : 1;
    return decide_next_crop_or_none(
      probe, offsets[top] + side * probe->crop_spacing_steps);
  }
  double x[3], y[3];
  for(uint32_t i = 0; i < 3; i++) {
    x[i] = (double)offsets[top - 1 + i];
    y[i] = scores[top - 1 + i];
  }
  ft_focus_verdict verdict = {0};
  if(fit_concave_log_parabola(x, y, &verdict.focus_peak_steps,
                              &verdict.in_focus_score_estimate,
                              &verdict.curve_k) == false) {
    return say_no_focus(FT_PROBE_WHY_FLAT);
  }
  if(fabs(verdict.focus_peak_steps - (double)probe->prior_centre_steps) >
     FT_PROBE_SINGLE_PASS_FAR_STEPS) {
    return say_no_focus(FT_PROBE_WHY_FAR);
  }
  verdict.outcome = FT_PROBE_DONE;
  verdict.why_no_focus = FT_PROBE_WHY_FOUND;
  verdict.bracketed_curve_k_or_0 = verdict.curve_k;
  return verdict;
}

ft_focus_verdict ft_judge_focus_probe(const ft_focus_probe* probe) {
  ft_focus_verdict verdict = {0};
  uint32_t count = probe->crop_count;
  int64_t offsets[FT_PROBE_CROPS_MAX];
  double scores[FT_PROBE_CROPS_MAX];
  verdict.outcome = FT_PROBE_NONE;
  verdict.why_no_focus = FT_PROBE_WHY_SCORE;
  if(count == 0) return verdict;
  for(uint32_t i = 0; i < count; i++) {
    if(!(probe->scan_order_scores[i] >= 0) ||
       isfinite(probe->scan_order_scores[i]) == false) {
      return verdict;
    }
  }
  insertion_sort_crops_by_offset(probe->scan_order_offsets_steps,
                                 probe->scan_order_scores, count, offsets,
                                 scores);
  floor_scores_to_keep_logs_finite(scores, count);
  if(probe->is_single_pass)
    return judge_single_pass(probe, offsets, scores, count);
  if(probe->band_reference_score_or_0 > 0 &&
     has_decided_by_reference_rule3(probe, offsets, scores, count, &verdict)) {
    return verdict;
  }
  int64_t step = probe->crop_spacing_steps;
  if(count == 1) {
    int64_t low = probe->prior_centre_steps - step;
    int64_t high = probe->prior_centre_steps + step;
    int64_t other_side = is_scanned(offsets, 1, low) ? high : low;
    return decide_next_crop_or_none(probe, other_side);
  }
  uint32_t top = 0, bottom = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[top]) top = i;
    if(scores[i] < scores[bottom]) bottom = i;
  }
  bool is_every_crop_at_the_floor = scores[top] <= FT_PROBE_SCORE_FLOOR;
  if(is_every_crop_at_the_floor) {
    verdict.why_no_focus = FT_PROBE_WHY_FLAT;
    return verdict;
  }
  double span = (double)(offsets[count - 1] - offsets[0]);
  bool is_flat_over_a_wide_span_rule_4f =
    count >= 3 &&
    span >= 2 * probe->dof95_steps &&
    (scores[top] - scores[bottom]) / scores[top] < FT_PROBE_FLAT_MAX_SHARE;
  if(is_flat_over_a_wide_span_rule_4f) {
    verdict.why_no_focus = FT_PROBE_WHY_FLAT;
    return verdict;
  }
  bool is_bracketed_rule_4d = top > 0 && top < count - 1;
  if(is_bracketed_rule_4d) {
    double x[3], y[3], peak, top_score, k;
    for(int i = 0; i < 3; i++) {
      x[i] = (double)offsets[top - 1 + i];
      y[i] = scores[top - 1 + i];
    }
    verdict.outcome = FT_PROBE_DONE;
    verdict.why_no_focus = FT_PROBE_WHY_FOUND;
    if(fit_concave_log_parabola(x, y, &peak, &top_score, &k)) {
      verdict.focus_peak_steps = peak;
      verdict.in_focus_score_estimate = top_score;
      verdict.bracketed_curve_k_or_0 = k;
      verdict.curve_k = k;
    } else {
      verdict.focus_peak_steps = x[1];
      verdict.in_focus_score_estimate = y[1];
      verdict.curve_k = probe->curve_k_model_times_width_ratio;
    }
    return verdict;
  }
  uint32_t end_neighbour_rule_4b = top == 0 ? 1 : count - 2;
  uint32_t low = top < end_neighbour_rule_4b ? top : end_neighbour_rule_4b;
  uint32_t high = top < end_neighbour_rule_4b ? end_neighbour_rule_4b : top;
  double peak = estimate_peak_from_two_crops(
    (double)offsets[low], scores[low], (double)offsets[high], scores[high],
    probe->curve_k_model_times_width_ratio);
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
  return decide_next_crop_or_none(probe, next);
}

double ft_get_probe_curve_score(double peak_steps, double top_score,
                                double curve_k, double offset_steps) {
  double from_peak = offset_steps - peak_steps;
  return top_score * exp(-curve_k * from_peak * from_peak);
}
