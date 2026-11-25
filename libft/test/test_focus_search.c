/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_focus_search (notes/specs/2026-11-25-focus-search-design.md): the
 * search on simulated curves (Gaussian, heavy-tailed, 0.3-1 x the
 * model's width, 1 % noise) keeps the spec's crop counts and misses by
 * at most ~DOF95/2; the box ledger's eight 5-crop sweeps: two crops give
 * their peak; the one-crop rule with a reference; every reason for no
 * peak; the free check after the scan. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "ft_focus_search.h"
#include "test/ftest.h"

static uint32_t g_seed = 2025;

/* uniform 0..1 (an LCG: the same numbers every run) */
static double uniform(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return ((double)(g_seed >> 8) + 0.5) / 16777216.0;
}

/* a standard normal (Box-Muller) */
static double normal(void) {
  return sqrt(-2 * log(uniform())) * cos(6.283185307179586 * uniform());
}

/* a curve: peak at 0, k = k_model x width, a share of tail (a Lorentz
 * blend: heavier than a Gaussian far out) */
typedef struct curve {
  double k, tail;
} curve;

static double score_of(const curve* c, double x) {
  double g = exp(-c->k * x * x), l = 1 / (1 + c->k * x * x);
  return (1 - c->tail) * g + c->tail * l;
}

/* one search from centre: the crops it took, the miss (steps; NAN: no
 * peak) */
static uint32_t run_search(const curve* c, double dof, int64_t step,
                           int64_t centre, double width_ratio, double noise,
                           double* miss) {
  ft_focus_search search;
  int64_t first[2];
  ft_begin_focus_search(&search, dof, step, centre, width_ratio, 0, 1, 16000);
  /* a learned bucket knows its typical in-focus score too (the curve's
   * top here, 1) */
  if(width_ratio > 0) ft_set_focus_typical(&search, 1.0);
  uint32_t n = ft_get_first_focus_crops(&search, first);
  for(uint32_t i = 0; i < n; i++) {
    ft_add_focus_crop(&search, first[i],
                      score_of(c, (double)first[i]) * (1 + noise * normal()));
  }
  for(;;) {
    ft_search_decision d = ft_decide_focus_search(&search);
    switch(d.outcome) {
      case FT_SEARCH_NEXT:
        ft_add_focus_crop(
          &search, d.next_steps,
          score_of(c, (double)d.next_steps) * (1 + noise * normal()));
        break;
      case FT_SEARCH_DONE:
        *miss = fabs(d.peak_steps);
        return search.crop_count;
      case FT_SEARCH_NONE:
        *miss = NAN;
        return search.crop_count;
    }
  }
}

/* trials searches with the prior off by error_steps (alternating sides):
 * the mean crops and the worst miss in DOF95 */
static void simulate(double dof, int64_t step, double width, double tail,
                     double error_steps, int is_learned, double* mean_crops,
                     double* worst_dof) {
  const int trials = 200;
  curve c = {ft_get_focus_width_k(dof) * width, tail};
  double total = 0, worst = 0;
  for(int t = 0; t < trials; t++) {
    double ratio = is_learned ? width * (0.8 + 0.4 * uniform()) : 0;
    int64_t centre = (int64_t)((t % 2 ? 1 : -1) * error_steps);
    double miss;
    total += run_search(&c, dof, step, centre, ratio, 0.01, &miss);
    if(isnan(miss) || miss / dof > worst) worst = isnan(miss) ? 99 : miss / dof;
  }
  *mean_crops = total / trials;
  *worst_dof = worst;
}

static void check_simulated(void) {
  /* 1700, 2450, 6300 ppi bin 1: DOF95 and step (DOF95/2, >= 500) */
  const double dofs[3] = {4535, 2498, 651};
  const int64_t steps[3] = {2250, 1250, 500};
  const double widths[4] = {1.0, 0.5, 0.5, 0.3};
  const double tails[4] = {0.0, 0.0, 0.5, 0.5};
  double worst_all = 0;
  for(int r = 0; r < 3; r++) {
    for(int w = 0; w < 4; w++) {
      for(int is_learned = 0; is_learned < 2; is_learned++) {
        double mean, worst;
        /* the prior within a quarter step: 2 crops; a first search
         * (width not measured) stops at 2 only within 0.12 DOF95, else 3 */
        simulate(dofs[r], steps[r], widths[w], tails[w], steps[r] / 4.0,
                 is_learned, &mean, &worst);
        CHECK(mean <= (is_learned ? 2.25 : 3.0));
        if(worst > worst_all) worst_all = worst;
        /* two steps off: about 4 */
        simulate(dofs[r], steps[r], widths[w], tails[w], 2.0 * steps[r],
                 is_learned, &mean, &worst);
        CHECK(mean <= 4.2);
        if(worst > worst_all) worst_all = worst;
        /* the model's width exactly: a tight miss */
        if(w == 0) CHECK(worst < 0.3);
      }
    }
  }
  /* the widest, heaviest-tailed curves still within ~DOF95/2 */
  CHECK(worst_all < 0.6);
}

/* the box ledger's 5-crop sweeps (2026-11-14..16): ppi, the inner pair's
 * scores at -step and +step, the 5-crop peak (ft_find_peak) */
static void check_ledger(void) {
  static const struct {
    double ppi;
    int64_t step;
    double low, high, peak;
  } sweeps[] = {
    {1500, 2750, 0.0608, 0.0585, -518},  {1680, 2250, 0.0942, 0.0871, -823},
    {1674, 2300, 0.0747, 0.0806, 1485},  {1682, 2250, 0.1299, 0.1320, 213},
    {1678, 2300, 0.1430, 0.1509, 865},   {1500, 2750, 0.0870, 0.0819, -961},
    {1731, 2150, 0.0732, 0.0580, -2438},
  };
  for(size_t i = 0; i < sizeof sweeps / sizeof sweeps[0]; i++) {
    /* ft_estimate_depth_of_field95 at ppi, bin 1 (ft_focus.c) */
    double m = 3.4799e-4 * sweeps[i].ppi;
    double dof = 980.0 * (1 + m) / (m * m);
    ft_focus_search search;
    ft_begin_focus_search(&search, dof, sweeps[i].step, 0, 1.0, 0, 1, 16000);
    ft_set_focus_typical(&search, fmax(sweeps[i].low, sweeps[i].high));
    ft_add_focus_crop(&search, -sweeps[i].step, sweeps[i].low);
    ft_add_focus_crop(&search, sweeps[i].step, sweeps[i].high);
    ft_search_decision d = ft_decide_focus_search(&search);
    if(d.outcome == FT_SEARCH_DONE) {
      CHECK(fabs(d.peak_steps - sweeps[i].peak) < 0.15 * dof);
    } else {
      /* the estimate past the pair: the next crop goes that way */
      CHECK(d.outcome == FT_SEARCH_NEXT);
      CHECK((d.next_steps > 0) == (sweeps[i].peak > 0));
    }
  }
}

static void check_reference(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_search search;
  int64_t first[2];
  /* in focus at the prior: one crop */
  ft_begin_focus_search(&search, dof, 500, 100, 1.0, 1.0, 1, 16000);
  CHECK(ft_get_first_focus_crops(&search, first) == 1 && first[0] == 100);
  ft_add_focus_crop(&search, 100, score_of(&c, 100) * 1.0);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE && d.peak_steps == 100);
  /* 400 off: the shortfall's distance on the lean side, then the agreeing
   * place, then in focus there */
  ft_begin_focus_search(&search, dof, 500, -400, 1.0, 1.0, 1, 16000);
  ft_add_focus_crop(&search, -400, score_of(&c, -400));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_steps == 0);
  ft_add_focus_crop(&search, 0, score_of(&c, 0));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE && fabs(d.peak_steps) < 1);
  /* 400 off the other way: the lean side misses, the second crop finds
   * the agreeing place */
  ft_begin_focus_search(&search, dof, 500, 400, 1.0, 1.0, 1, 16000);
  ft_add_focus_crop(&search, 400, score_of(&c, 400));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_steps == 800);
  ft_add_focus_crop(&search, 800, score_of(&c, 800));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && llabs(d.next_steps) < 5);
  ft_add_focus_crop(&search, d.next_steps, score_of(&c, (double)d.next_steps));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE && fabs(d.peak_steps) < 5);
}

static void check_none(void) {
  const double dof = 651;
  ft_focus_search search;
  ft_search_decision d;
  /* a crop with no score */
  ft_begin_focus_search(&search, dof, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -500, 0.05);
  ft_add_focus_crop(&search, 500, NAN);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why == FT_SEARCH_WHY_SCORE);
  /* flat over three crops spanning 2 DOF95 */
  ft_begin_focus_search(&search, dof, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -500, 0.0500);
  ft_add_focus_crop(&search, 500, 0.0501);
  ft_add_focus_crop(&search, 1000, 0.0502);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why == FT_SEARCH_WHY_FLAT);
  /* two crops with no grain above the noise (a dense band, both 0): they
   * do not agree, no texture (hardware 2026-11-25, frame 7) */
  ft_begin_focus_search(&search, dof, 500, -1199, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -1699, 0);
  ft_add_focus_crop(&search, -699, 0);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why == FT_SEARCH_WHY_FLAT);
  /* one at 0 beside a sharper one: very soft there, the search goes on */
  ft_begin_focus_search(&search, dof, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -500, 0);
  ft_add_focus_crop(&search, 500, 0.05);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_steps > 500);
  /* two crops far out on the tail, where the score flattens (hardware
   * 2026-11-25, frame 7: 1750 steps off at 6300, its focus +550 scoring
   * 0.066; the learned width 2.09): they read like a peak between them,
   * but the sharper is under half the typical in-focus score: not a stop */
  ft_begin_focus_search(&search, dof, 500, -1199, 2.093, 0, 1, 16000);
  ft_set_focus_typical(&search, 0.075);
  ft_add_focus_crop(&search, -1699, 0.0103);
  ft_add_focus_crop(&search, -699, 0.0153);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_steps > -699);
  /* the same two with no typical score known: no two-crop stop either */
  ft_set_focus_typical(&search, 0);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT);
  /* the same two near a typical score they reach: the stop */
  ft_set_focus_typical(&search, 0.02);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE);
  /* rising toward the reach */
  ft_begin_focus_search(&search, dof, 500, 1000, 0, 0, 1, 1600);
  ft_add_focus_crop(&search, 500, 0.04);
  ft_add_focus_crop(&search, 1500, 0.05);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why == FT_SEARCH_WHY_REACH);
  /* still rising after every crop a search may take */
  ft_begin_focus_search(&search, dof, 500, 0, 0, 0, 1, 1000000);
  for(int i = 0; i < FT_SEARCH_CROPS_MAX; i++) {
    ft_add_focus_crop(&search, i * 500, 0.04 + 0.01 * i);
  }
  CHECK(ft_add_focus_crop(&search, 9999, 1.0) == false);
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why == FT_SEARCH_WHY_CROPS);
  CHECK(ft_describe_search_why(FT_SEARCH_WHY_FLAT)[0] != 0);
}

static void check_after_scan(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof) * 0.5, 0};
  ft_focus_search search;
  /* crops at -500 and +500 around a peak at +60; the window at +60 */
  ft_begin_focus_search(&search, dof, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -440, score_of(&c, -500));
  ft_add_focus_crop(&search, 560, score_of(&c, 500));
  double peak, k, top;
  CHECK(
    ft_check_focus_after_scan(&search, 60, score_of(&c, 0), &peak, &k, &top));
  CHECK(fabs(peak - 60) < 1);
  CHECK(fabs(k / c.k - 1) < 1e-6);
  CHECK(fabs(top - 1) < 1e-9);
  /* a window off to one side: its two nearest crops */
  CHECK(ft_check_focus_after_scan(&search, -900, score_of(&c, -960), &peak, &k,
                                  &top));
  CHECK(fabs(peak - 60) < 1);
  /* no window score */
  CHECK(ft_check_focus_after_scan(&search, 0, 0, &peak, &k, &top) == false);
}

int main(void) {
  check_simulated();
  check_ledger();
  check_reference();
  check_none();
  check_after_scan();
  return TEST_DONE();
}
