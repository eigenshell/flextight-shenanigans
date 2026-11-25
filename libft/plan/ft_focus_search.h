/* SPDX-License-Identifier: GPL-2.0-or-later */
/* One focus search (notes/specs/2026-11-25-focus-search-design.md rules
 * 3, 4 and 7): the crops scanned so far decide the next crop's offset or
 * the focus. Pure: no heap, no I/O; the page drives it one crop at a
 * time (Sancho scans, the page scores and answers).
 *
 * Near its peak a crop's score S against the tandem offset x is a
 * Gaussian: ln S = ln A - k (x - p)^2. The lens model gives k from the
 * 95 % depth of field (S >= 0.95 A within +-DOF95/2):
 *   k = ln(1 / 0.95) / (DOF95 / 2)^2
 * The picture's A cancels in the ratio of two crops, so two crops a and b
 * give the peak:
 *   p = (a + b) / 2 + ln(S_b / S_a) / (2 k (b - a))
 * Real curves can be wider than the model (k down to ~0.3 x), so a
 * bucket's measured width (its history's k ratio) is used once known. */
#ifndef FT_FOCUS_SEARCH_H
#define FT_FOCUS_SEARCH_H

#include <stdbool.h>
#include <stdint.h>

/* crops one search may scan (Sancho's SC_FOCUS_CROPS_MAX) */
#define FT_SEARCH_CROPS_MAX 8
/* rule 3: a crop at >= 99 % of the band's in-focus score is in focus
 * (1 % crop noise + 1.8 % reference noise keep it >= 95 % true) */
#define FT_SEARCH_IN_FOCUS 0.99
/* rule 4c, width not measured yet: two crops are enough when their peak
 * is this many DOF95 from the start or closer (then the true peak stays
 * within DOF95 / 2 even when k is 0.3 x the model's) */
#define FT_SEARCH_LOOSE_DOF95 0.12
/* rule 4f: three or more crops over >= 2 DOF95 within 3 %: no texture */
#define FT_SEARCH_FLAT 0.03
/* scores under this count as it: the grain score far out of focus is 0
 * (noise only), very soft, and its logarithm must stay finite */
#define FT_SEARCH_SCORE_FLOOR 1e-6
/* rule 4c: two crops stop the search only when the sharper scored at
 * least this share of the holder + bucket's typical in-focus score. Far
 * out of focus the score flattens onto a floor, and two crops there read
 * like a peak between them (hardware 2026-11-25, 6300: crops 1750 steps
 * off scored 0.010 and 0.015, in focus that frame scored 0.066, the
 * strip's frames 0.062-0.087) */
#define FT_SEARCH_TYPICAL_SHARE 0.5

/* One search's state. */
typedef struct ft_focus_search {
  /* where it started (the prior), tandem steps */
  int64_t centre_steps;
  /* the step between crops (ft_get_share_focus_step) */
  int64_t step_steps;
  /* the 95 % depth of field at this scale and bin */
  double dof95_steps;
  /* the curve's k (ln S = ln A - k (x - p)^2): the model's x the
   * bucket's width ratio */
  double width_k;
  /* the bucket's width was measured (a ratio was given) */
  bool is_width_known;
  /* the band's in-focus score from before (rule 3); 0: none */
  double reference_score;
  /* the holder + bucket's typical in-focus score (rule 4c); 0: unknown,
   * and then two crops never stop the search */
  double typical_score;
  /* +1 or -1: the side rule 3 tries first */
  int32_t lean;
  /* no crop goes past +-reach_steps */
  int64_t reach_steps;
  /* the crops so far, in the order scanned */
  uint32_t crop_count;
  int64_t offsets_steps[FT_SEARCH_CROPS_MAX];
  double scores[FT_SEARCH_CROPS_MAX];
} ft_focus_search;

/* What the crops so far say. */
typedef enum ft_search_outcome {
  /* scan next_steps, then decide again */
  FT_SEARCH_NEXT,
  /* the focus is found: peak_steps */
  FT_SEARCH_DONE,
  /* no focus: why */
  FT_SEARCH_NONE
} ft_search_outcome;

/* Why a search found no focus. */
typedef enum ft_search_why {
  /* it did find one */
  FT_SEARCH_WHY_FOUND,
  /* a crop's score is not a positive number */
  FT_SEARCH_WHY_SCORE,
  /* three or more crops over >= 2 DOF95, all within 3 %: no texture */
  FT_SEARCH_WHY_FLAT,
  /* the next crop would pass the reach (calibration rule a) */
  FT_SEARCH_WHY_REACH,
  /* FT_SEARCH_CROPS_MAX crops and no peak */
  FT_SEARCH_WHY_CROPS
} ft_search_why;

/* A decision. */
typedef struct ft_search_decision {
  ft_search_outcome outcome;
  /* FT_SEARCH_NEXT: the next crop's offset */
  int64_t next_steps;
  /* FT_SEARCH_DONE: the focus */
  double peak_steps;
  /* FT_SEARCH_DONE: the in-focus score, estimated */
  double top_score;
  /* FT_SEARCH_DONE: the curve's k when three crops bracketed the peak
   * (a width measured); 0 otherwise */
  double measured_k;
  /* FT_SEARCH_NONE: why */
  ft_search_why why;
} ft_search_decision;

/* The model's k at this 95 % depth of field: ln(1/0.95) / (DOF95/2)^2. */
double ft_get_focus_width_k(double dof95_steps);

/* A new search.
 *
 * dof95_steps      the 95 % depth of field (ft_estimate_depth_of_field95)
 * step_steps       the step between crops (ft_get_share_focus_step)
 * centre_steps     the prior: where it starts
 * width_ratio      the bucket's measured k / the model's; 0: not measured
 * reference_score  the band's in-focus score from before; 0: none
 * lean             +1 or -1: rule 3's first side (0 counts as +1)
 * reach_steps      no crop past +-reach_steps */
void ft_begin_focus_search(ft_focus_search* search, double dof95_steps,
                           int64_t step_steps, int64_t centre_steps,
                           double width_ratio, double reference_score,
                           int32_t lean, int64_t reach_steps);

/* The holder + bucket's typical in-focus score (the median of its
 * history's, ft_get_focusmap_typical; 0: unknown): what rule 4c's
 * two-crop stop needs. ft_begin_focus_search starts it at 0. */
void ft_set_focus_typical(ft_focus_search* search, double typical_score);

/* The crops to scan first: one at the centre with a reference (rule 3),
 * else two at centre - step and centre + step (rule 4a). Returns how
 * many. */
uint32_t ft_get_first_focus_crops(const ft_focus_search* search,
                                  int64_t offsets_steps[2]);

/* One crop's score. Returns false (nothing added) when the search is
 * full. */
bool ft_add_focus_crop(ft_focus_search* search, int64_t offset_steps,
                       double score);

/* What the crops so far say: the next crop, the focus, or none. */
ft_search_decision ft_decide_focus_search(const ft_focus_search* search);

/* The reason in words ("" for FT_SEARCH_WHY_FOUND). */
const char* ft_describe_search_why(ft_search_why why);

/* Rule 7, after the window scanned at window_steps: its own lines over
 * the crop band scored window_score, one more point at no extra pass.
 * The log-parabola through it and its nearest crop on each side (else
 * its two nearest crops) gives the peak, its k and its top.
 *
 * Returns false (outputs untouched) with fewer than three usable points
 * or no peak (the three not concave). */
bool ft_check_focus_after_scan(const ft_focus_search* search,
                               int64_t window_steps, double window_score,
                               double* peak_steps, double* measured_k,
                               double* top_score);

#endif
