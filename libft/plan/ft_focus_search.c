/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_search.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

/* ln(1 / 0.95): the 95 % depth of field's drop in ln S */
#define LN_ONE_OVER_95 0.05129329438755058

double ft_get_focus_width_k(double dof95_steps) {
  double half = dof95_steps / 2;
  return half > 0 ? LN_ONE_OVER_95 / (half * half) : 0;
}

void ft_begin_focus_search(ft_focus_search* search, double dof95_steps,
                           int64_t step_steps, int64_t centre_steps,
                           double width_ratio, double reference_score,
                           int32_t lean, int64_t reach_steps) {
  search->centre_steps = centre_steps;
  search->step_steps = step_steps > 0 ? step_steps : 1;
  search->dof95_steps = dof95_steps;
  search->is_width_known = width_ratio > 0 && isfinite(width_ratio);
  search->width_k = ft_get_focus_width_k(dof95_steps) *
                    (search->is_width_known ? width_ratio : 1.0);
  search->reference_score =
    reference_score > 0 && isfinite(reference_score) ? reference_score : 0;
  search->typical_score = 0;
  search->lean = lean < 0 ? -1 : 1;
  search->reach_steps = reach_steps;
  search->crop_count = 0;
}

void ft_set_focus_typical(ft_focus_search* search, double typical_score) {
  search->typical_score =
    typical_score > 0 && isfinite(typical_score) ? typical_score : 0;
}

uint32_t ft_get_first_focus_crops(const ft_focus_search* search,
                                  int64_t offsets_steps[2]) {
  if(search->reference_score > 0) {
    offsets_steps[0] = search->centre_steps;
    return 1;
  }
  offsets_steps[0] = search->centre_steps - search->step_steps;
  offsets_steps[1] = search->centre_steps + search->step_steps;
  return 2;
}

bool ft_add_focus_crop(ft_focus_search* search, int64_t offset_steps,
                       double score) {
  if(search->crop_count >= FT_SEARCH_CROPS_MAX) return false;
  search->offsets_steps[search->crop_count] = offset_steps;
  search->scores[search->crop_count] = score;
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

/* The crops sorted by offset into offsets and scores (at most
 * FT_SEARCH_CROPS_MAX + 1 entries). */
static void sort_crops(const int64_t* in_offsets, const double* in_scores,
                       uint32_t count, int64_t* offsets, double* scores) {
  for(uint32_t i = 0; i < count; i++) {
    /* insertion sort: shift the larger ones right, put this one in */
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

/* The log-parabola through three points (x ascending, y > 0): its top x
 * and y and its k (the curvature of ln y, positive when concave).
 * Returns false when not concave. */
static bool fit_log_parabola(const double x[3], const double y[3], double* peak,
                             double* top, double* k) {
  double l0 = log(y[0]), l1 = log(y[1]), l2 = log(y[2]);
  /* divided differences: the slopes, then the change of slope */
  double slope_low = (l1 - l0) / (x[1] - x[0]);
  double slope_high = (l2 - l1) / (x[2] - x[1]);
  double curve = (slope_high - slope_low) / (x[2] - x[0]);
  if(!(curve < 0)) return false;
  double p = (x[0] + x[1]) / 2 - slope_low / (2 * curve);
  *peak = p;
  *k = -curve;
  *top = exp(l0 + slope_low * (p - x[0]) + curve * (p - x[0]) * (p - x[1]));
  return true;
}

/* The peak two crops a < b give with the curve's k (ln ratio). */
static double estimate_peak(double a, double score_a, double b, double score_b,
                            double k) {
  return (a + b) / 2 + log(score_b / score_a) / (2 * k * (b - a));
}

/* How far from the peak a score lies, given the in-focus score. */
static double distance_from_top(double top, double score, double k) {
  if(score >= top) return 0;
  return sqrt(log(top / score) / k);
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

/* A NEXT decision for offset, or NONE when the crops are used up or it
 * passes the reach. */
static ft_search_decision next_crop(const ft_focus_search* search,
                                    int64_t offset) {
  ft_search_decision decision = {0};
  if(search->crop_count >= FT_SEARCH_CROPS_MAX) {
    decision.outcome = FT_SEARCH_NONE;
    decision.why = FT_SEARCH_WHY_CROPS;
    return decision;
  }
  if(offset > search->reach_steps || offset < -search->reach_steps) {
    decision.outcome = FT_SEARCH_NONE;
    decision.why = FT_SEARCH_WHY_REACH;
    return decision;
  }
  decision.outcome = FT_SEARCH_NEXT;
  decision.next_steps = offset;
  return decision;
}

static int64_t round_steps(double steps) {
  return (int64_t)(steps < 0 ? steps - 0.5 : steps + 0.5);
}

/* Rule 3, a reference score known: true with *decision set, false when
 * the general search (rule 4) takes over. */
static bool decide_with_reference(const ft_focus_search* search,
                                  const int64_t* offsets, const double* scores,
                                  uint32_t count,
                                  ft_search_decision* decision) {
  double reference = search->reference_score, k = search->width_k;
  uint32_t best = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[best]) best = i;
  }
  if(scores[best] >= FT_SEARCH_IN_FOCUS * reference) {
    decision->outcome = FT_SEARCH_DONE;
    decision->peak_steps = (double)offsets[best];
    decision->top_score = reference;
    return true;
  }
  if(count == 1) {
    /* the shortfall gives the distance; the side is a guess (lean) */
    double distance = distance_from_top(reference, scores[0], k);
    double most = 2.0 * (double)search->step_steps;
    if(distance > most) distance = most;
    *decision =
      next_crop(search, offsets[0] + search->lean * round_steps(distance));
    return true;
  }
  if(count == 2) {
    /* each crop puts the peak at one of two places; take the pair of
     * places (one from each crop) that agree best */
    double first[2], second[2];
    double d0 = distance_from_top(reference, scores[0], k);
    double d1 = distance_from_top(reference, scores[1], k);
    first[0] = (double)offsets[0] - d0;
    first[1] = (double)offsets[0] + d0;
    second[0] = (double)offsets[1] - d1;
    second[1] = (double)offsets[1] + d1;
    double best_gap = INFINITY, peak = 0;
    for(int i = 0; i < 2; i++) {
      for(int j = 0; j < 2; j++) {
        double gap = fabs(first[i] - second[j]);
        if(gap < best_gap) {
          best_gap = gap;
          peak = (first[i] + second[j]) / 2;
        }
      }
    }
    int64_t next = round_steps(peak);
    bool is_near_crop =
      absolute_steps(next - offsets[0]) < search->step_steps / 4 ||
      absolute_steps(next - offsets[1]) < search->step_steps / 4;
    if(best_gap <= search->dof95_steps / 2 && is_near_crop == false) {
      *decision = next_crop(search, next);
      return true;
    }
  }
  return false;
}

ft_search_decision ft_decide_focus_search(const ft_focus_search* search) {
  ft_search_decision decision = {0};
  uint32_t count = search->crop_count;
  int64_t offsets[FT_SEARCH_CROPS_MAX];
  double scores[FT_SEARCH_CROPS_MAX];
  decision.outcome = FT_SEARCH_NONE;
  decision.why = FT_SEARCH_WHY_SCORE;
  if(count == 0) return decision;
  for(uint32_t i = 0; i < count; i++) {
    if(!(search->scores[i] >= 0) || isfinite(search->scores[i]) == false) {
      return decision;
    }
  }
  sort_crops(search->offsets_steps, search->scores, count, offsets, scores);
  /* a score of 0 (the grain score far out of focus: noise only) is very
   * soft, not unusable: a floor keeps its logarithm finite */
  for(uint32_t i = 0; i < count; i++) {
    if(scores[i] < FT_SEARCH_SCORE_FLOOR) scores[i] = FT_SEARCH_SCORE_FLOOR;
  }
  if(search->reference_score > 0 &&
     decide_with_reference(search, offsets, scores, count, &decision)) {
    return decision;
  }
  int64_t step = search->step_steps;
  if(count == 1) {
    /* a lone crop with no reference to judge it by: the other side */
    int64_t low = search->centre_steps - step;
    int64_t high = search->centre_steps + step;
    return next_crop(search, is_scanned(offsets, 1, low) ? high : low);
  }
  uint32_t top = 0, bottom = 0;
  for(uint32_t i = 1; i < count; i++) {
    if(scores[i] > scores[top]) top = i;
    if(scores[i] < scores[bottom]) bottom = i;
  }
  /* every crop at the floor: no grain above the noise anywhere (a dense
   * band): they do not agree, they say nothing */
  if(scores[top] <= FT_SEARCH_SCORE_FLOOR) {
    decision.why = FT_SEARCH_WHY_FLAT;
    return decision;
  }
  /* rule 4f: flat over a wide span: no texture */
  double span = (double)(offsets[count - 1] - offsets[0]);
  if(count >= 3 &&
     span >= 2 * search->dof95_steps &&
     (scores[top] - scores[bottom]) / scores[top] < FT_SEARCH_FLAT) {
    decision.why = FT_SEARCH_WHY_FLAT;
    return decision;
  }
  /* rule 4d: bracketed: the free log-parabola through the three */
  if(top > 0 && top < count - 1) {
    double x[3], y[3], peak, top_score, k;
    for(int i = 0; i < 3; i++) {
      x[i] = (double)offsets[top - 1 + i];
      y[i] = scores[top - 1 + i];
    }
    decision.outcome = FT_SEARCH_DONE;
    decision.why = FT_SEARCH_WHY_FOUND;
    if(fit_log_parabola(x, y, &peak, &top_score, &k)) {
      decision.peak_steps = peak;
      decision.top_score = top_score;
      decision.measured_k = k;
    } else {
      decision.peak_steps = x[1];
      decision.top_score = y[1];
    }
    return decision;
  }
  /* the highest crop at an end: its neighbour and it give the peak with
   * the known width (rule 4b) */
  uint32_t neighbour = top == 0 ? 1 : count - 2;
  uint32_t low = top < neighbour ? top : neighbour;
  uint32_t high = top < neighbour ? neighbour : top;
  double peak =
    estimate_peak((double)offsets[low], scores[low], (double)offsets[high],
                  scores[high], search->width_k);
  if(count == 2) {
    /* rule 4c: two crops are enough when the peak is near the start and
     * the sharper of them is near focus at all: at least a share of the
     * typical in-focus score (far out the scores flatten onto a floor,
     * and two there look like a peak between them) */
    double limit = search->is_width_known
                     ? (double)step / 2
                     : FT_SEARCH_LOOSE_DOF95 * search->dof95_steps;
    bool is_near_focus =
      search->typical_score > 0 &&
      scores[top] >= FT_SEARCH_TYPICAL_SHARE * search->typical_score;
    if(is_near_focus && fabs(peak - (double)search->centre_steps) <= limit) {
      double from_top = (double)offsets[top] - peak;
      decision.outcome = FT_SEARCH_DONE;
      decision.why = FT_SEARCH_WHY_FOUND;
      decision.peak_steps = peak;
      decision.top_score =
        scores[top] * exp(search->width_k * from_top * from_top);
      return decision;
    }
  }
  /* rule 4e: past the highest end crop, at the estimate but at least one
   * step and at most two beyond it (heavy tails make the estimate fall
   * short far from the peak) */
  int32_t side = top == count - 1 ? 1 : -1;
  double ahead = side * (peak - (double)offsets[top]);
  if(ahead < (double)step) ahead = (double)step;
  if(ahead > 2.0 * (double)step) ahead = 2.0 * (double)step;
  int64_t next = offsets[top] + side * round_steps(ahead);
  while(is_scanned(offsets, count, next)) next += side * step;
  return next_crop(search, next);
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
    double score = search->scores[i];
    /* the window's own point wins over a crop at the same offset */
    if(score > 0 &&
       isfinite(score) &&
       search->offsets_steps[i] != window_steps) {
      in_offsets[count] = search->offsets_steps[i];
      in_scores[count] = score;
      count++;
    }
  }
  in_offsets[count] = window_steps;
  in_scores[count] = window_score;
  count++;
  if(count < 3) return false;
  sort_crops(in_offsets, in_scores, count, offsets, scores);
  uint32_t at = 0;
  while(offsets[at] != window_steps) at++;
  /* the window and a crop on each side; at an end, its two nearest */
  uint32_t first = at == 0 ? 0 : at == count - 1 ? count - 3 : at - 1;
  double x[3], y[3], peak, top, k;
  for(int i = 0; i < 3; i++) {
    x[i] = (double)offsets[first + i];
    y[i] = scores[first + i];
  }
  if(fit_log_parabola(x, y, &peak, &top, &k) == false) return false;
  *peak_steps = peak;
  *measured_k = k;
  *top_score = top;
  return true;
}
