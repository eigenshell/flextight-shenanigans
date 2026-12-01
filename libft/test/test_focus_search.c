/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_search.h"
#include "test/ftest.h"

#define CURVE_TOP_SCORE 1.0

static uint32_t g_seed = 2025;

static double repeatable_uniform_0_to_1(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return ((double)(g_seed >> 8) + 0.5) / 16777216.0;
}

static double standard_normal_box_muller(void) {
  return sqrt(-2 * log(repeatable_uniform_0_to_1())) *
         cos(6.283185307179586 * repeatable_uniform_0_to_1());
}

typedef struct curve {
  double k, lorentz_tail_share;
} curve;

static double score_of(const curve* c, double x) {
  double g = exp(-c->k * x * x), l = 1 / (1 + c->k * x * x);
  return (1 - c->lorentz_tail_share) * g + c->lorentz_tail_share * l;
}

static uint32_t run_search(const curve* c, double dof, int64_t step,
                           int64_t centre, double width_ratio, double noise,
                           double* miss_steps_or_nan) {
  ft_focus_search search;
  int64_t first[2];
  ft_begin_focus_search(&search, dof, step, centre, width_ratio, 0, 1, 16000);
  bool is_learned_bucket = width_ratio > 0;
  if(is_learned_bucket) ft_set_focus_typical(&search, CURVE_TOP_SCORE);
  uint32_t n = ft_get_first_focus_crops(&search, first);
  for(uint32_t i = 0; i < n; i++) {
    ft_add_focus_crop(&search, first[i],
                      score_of(c, (double)first[i]) *
                        (1 + noise * standard_normal_box_muller()));
  }
  for(;;) {
    ft_search_decision d = ft_decide_focus_search(&search);
    switch(d.outcome) {
      case FT_SEARCH_NEXT:
        ft_add_focus_crop(&search, d.next_crop_offset_steps,
                          score_of(c, (double)d.next_crop_offset_steps) *
                            (1 + noise * standard_normal_box_muller()));
        break;
      case FT_SEARCH_DONE:
        *miss_steps_or_nan = fabs(d.focus_peak_steps);
        return search.crop_count;
      case FT_SEARCH_NONE:
        *miss_steps_or_nan = NAN;
        return search.crop_count;
    }
  }
}

static void simulate_searches_with_the_prior_off_by(
  double dof, int64_t step, double width, double tail, double error_steps,
  int is_learned, double* mean_crops, double* worst_miss_in_dof95) {
  const int trials = 200;
  curve c = {ft_get_focus_width_k(dof) * width, tail};
  double total = 0, worst = 0;
  for(int t = 0; t < trials; t++) {
    double ratio =
      is_learned ? width * (0.8 + 0.4 * repeatable_uniform_0_to_1()) : 0;
    int64_t centre = (int64_t)((t % 2 ? 1 : -1) * error_steps);
    double miss;
    total += run_search(&c, dof, step, centre, ratio, 0.01, &miss);
    if(isnan(miss) || miss / dof > worst) worst = isnan(miss) ? 99 : miss / dof;
  }
  *mean_crops = total / trials;
  *worst_miss_in_dof95 = worst;
}

static void check_quarter_step_off_takes_2_crops_or_3_on_a_first_search(
  double mean_crops, int is_learned) {
  CHECK(mean_crops <= (is_learned ? 2.25 : 3.0));
}

static void check_two_steps_off_takes_about_4_crops(double mean_crops) {
  CHECK(mean_crops <= 4.2);
}

static void check_model_width_misses_under_0_3_dof95(double worst) {
  CHECK(worst < 0.3);
}

static void check_widest_heaviest_tails_miss_under_0_6_dof95(double worst) {
  CHECK(worst < 0.6);
}

static void test_search_on_simulated_curves(void) {
  const double dof95_at_1700_2450_6300_ppi[3] = {4535, 2498, 651};
  const int64_t steps_half_dof95_at_least_500[3] = {2250, 1250, 500};
  const double widths[4] = {1.0, 0.5, 0.5, 0.3};
  const double tails[4] = {0.0, 0.0, 0.5, 0.5};
  double worst_all = 0;
  for(int r = 0; r < 3; r++) {
    double dof = dof95_at_1700_2450_6300_ppi[r];
    int64_t step = steps_half_dof95_at_least_500[r];
    for(int w = 0; w < 4; w++) {
      for(int is_learned = 0; is_learned < 2; is_learned++) {
        double mean, worst;
        simulate_searches_with_the_prior_off_by(dof, step, widths[w], tails[w],
                                                step / 4.0, is_learned, &mean,
                                                &worst);
        check_quarter_step_off_takes_2_crops_or_3_on_a_first_search(mean,
                                                                    is_learned);
        if(worst > worst_all) worst_all = worst;
        simulate_searches_with_the_prior_off_by(dof, step, widths[w], tails[w],
                                                2.0 * step, is_learned, &mean,
                                                &worst);
        check_two_steps_off_takes_about_4_crops(mean);
        if(worst > worst_all) worst_all = worst;
        if(w == 0) check_model_width_misses_under_0_3_dof95(worst);
      }
    }
  }
  check_widest_heaviest_tails_miss_under_0_6_dof95(worst_all);
}

static void test_two_crops_find_the_ledger_sweeps_peaks(void) {
  static const struct {
    double ppi;
    int64_t step;
    double score_at_minus_step, score_at_plus_step, five_crop_peak;
  } sweeps[] = {
    {1500, 2750, 0.0608, 0.0585, -518},  {1680, 2250, 0.0942, 0.0871, -823},
    {1674, 2300, 0.0747, 0.0806, 1485},  {1682, 2250, 0.1299, 0.1320, 213},
    {1678, 2300, 0.1430, 0.1509, 865},   {1500, 2750, 0.0870, 0.0819, -961},
    {1731, 2150, 0.0732, 0.0580, -2438},
  };
  for(size_t i = 0; i < sizeof sweeps / sizeof sweeps[0]; i++) {
    double dof =
      ft_estimate_depth_of_field95_steps(&ft_lens_default, sweeps[i].ppi, 1);
    ft_focus_search search;
    ft_begin_focus_search(&search, dof, sweeps[i].step, 0, 1.0, 0, 1, 16000);
    ft_set_focus_typical(&search, fmax(sweeps[i].score_at_minus_step,
                                       sweeps[i].score_at_plus_step));
    ft_add_focus_crop(&search, -sweeps[i].step, sweeps[i].score_at_minus_step);
    ft_add_focus_crop(&search, sweeps[i].step, sweeps[i].score_at_plus_step);
    ft_search_decision d = ft_decide_focus_search(&search);
    if(d.outcome == FT_SEARCH_DONE) {
      CHECK(fabs(d.focus_peak_steps - sweeps[i].five_crop_peak) < 0.15 * dof);
    } else {
      CHECK(d.outcome == FT_SEARCH_NEXT);
      CHECK((d.next_crop_offset_steps > 0) == (sweeps[i].five_crop_peak > 0));
    }
  }
}

static void test_in_focus_at_the_prior_takes_one_crop(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_search search;
  int64_t first[2];
  ft_begin_focus_search(&search, dof, 500, 100, 1.0, 1.0, 1, 16000);
  CHECK(ft_get_first_focus_crops(&search, first) == 1 && first[0] == 100);
  ft_add_focus_crop(&search, 100, score_of(&c, 100) * 1.0);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE && d.focus_peak_steps == 100);
}

static void test_400_off_goes_the_shortfall_to_the_agreeing_place(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_search search;
  ft_begin_focus_search(&search, dof, 500, -400, 1.0, 1.0, 1, 16000);
  ft_add_focus_crop(&search, -400, score_of(&c, -400));
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_crop_offset_steps == 0);
  ft_add_focus_crop(&search, 0, score_of(&c, 0));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE && fabs(d.focus_peak_steps) < 1);
}

static void test_400_off_the_other_way_the_second_crop_finds_agreement(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_search search;
  ft_begin_focus_search(&search, dof, 500, 400, 1.0, 1.0, 1, 16000);
  ft_add_focus_crop(&search, 400, score_of(&c, 400));
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_crop_offset_steps == 800);
  ft_add_focus_crop(&search, 800, score_of(&c, 800));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && llabs(d.next_crop_offset_steps) < 5);
  ft_add_focus_crop(&search, d.next_crop_offset_steps,
                    score_of(&c, (double)d.next_crop_offset_steps));
  d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE && fabs(d.focus_peak_steps) < 5);
}

static void test_a_crop_without_a_score_is_no_peak(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -500, 0.05);
  ft_add_focus_crop(&search, 500, NAN);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why_no_focus == FT_SEARCH_WHY_SCORE);
}

static void test_flat_over_three_crops_spanning_2_dof95_is_no_peak(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -500, 0.0500);
  ft_add_focus_crop(&search, 500, 0.0501);
  ft_add_focus_crop(&search, 1000, 0.0502);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why_no_focus == FT_SEARCH_WHY_FLAT);
}

static void test_two_crops_both_without_grain_are_flat(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, -1199, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -1699, 0);
  ft_add_focus_crop(&search, -699, 0);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why_no_focus == FT_SEARCH_WHY_FLAT);
}

static void test_one_zero_beside_a_sharper_crop_searches_on(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&search, -500, 0);
  ft_add_focus_crop(&search, 500, 0.05);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_crop_offset_steps > 500);
}

static void begin_two_crops_far_out_on_the_tail(ft_focus_search* search) {
  ft_begin_focus_search(search, 651, 500, -1199, 2.093, 0, 1, 16000);
  ft_set_focus_typical(search, 0.075);
  ft_add_focus_crop(search, -1699, 0.0103);
  ft_add_focus_crop(search, -699, 0.0153);
}

static void test_tail_pair_under_half_the_typical_score_is_not_a_stop(void) {
  ft_focus_search search;
  begin_two_crops_far_out_on_the_tail(&search);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT && d.next_crop_offset_steps > -699);
}

static void test_tail_pair_without_a_typical_score_is_not_a_stop(void) {
  ft_focus_search search;
  begin_two_crops_far_out_on_the_tail(&search);
  ft_decide_focus_search(&search);
  ft_set_focus_typical(&search, 0);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NEXT);
}

static void test_tail_pair_near_a_typical_score_it_reaches_stops(void) {
  ft_focus_search search;
  begin_two_crops_far_out_on_the_tail(&search);
  ft_decide_focus_search(&search);
  ft_set_focus_typical(&search, 0);
  ft_decide_focus_search(&search);
  ft_set_focus_typical(&search, 0.02);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_DONE);
}

static void test_rising_toward_the_reach_is_no_peak(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 1000, 0, 0, 1, 1600);
  ft_add_focus_crop(&search, 500, 0.04);
  ft_add_focus_crop(&search, 1500, 0.05);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why_no_focus == FT_SEARCH_WHY_REACH);
}

static void test_still_rising_after_every_crop_allowed_is_no_peak(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 0, 0, 0, 1, 1000000);
  for(int i = 0; i < FT_SEARCH_CROPS_MAX; i++) {
    ft_add_focus_crop(&search, i * 500, 0.04 + 0.01 * i);
  }
  CHECK(ft_add_focus_crop(&search, 9999, 1.0) == false);
  ft_search_decision d = ft_decide_focus_search(&search);
  CHECK(d.outcome == FT_SEARCH_NONE && d.why_no_focus == FT_SEARCH_WHY_CROPS);
  CHECK(ft_describe_search_why(FT_SEARCH_WHY_FLAT)[0] != 0);
}

static void begin_crops_around_a_peak_at_60(ft_focus_search* search, curve* c) {
  c->k = ft_get_focus_width_k(651) * 0.5;
  c->lorentz_tail_share = 0;
  ft_begin_focus_search(search, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(search, -440, score_of(c, -500));
  ft_add_focus_crop(search, 560, score_of(c, 500));
}

static void test_after_scan_check_finds_the_peak_from_window_and_crops(void) {
  ft_focus_search search;
  curve c;
  begin_crops_around_a_peak_at_60(&search, &c);
  double peak, k, top;
  CHECK(
    ft_check_focus_after_scan(&search, 60, score_of(&c, 0), &peak, &k, &top));
  CHECK(fabs(peak - 60) < 1);
  CHECK(fabs(k / c.k - 1) < 1e-6);
  CHECK(fabs(top - 1) < 1e-9);
}

static void test_after_scan_window_to_one_side_uses_its_two_nearest_crops(
  void) {
  ft_focus_search search;
  curve c;
  begin_crops_around_a_peak_at_60(&search, &c);
  double peak, k, top;
  CHECK(ft_check_focus_after_scan(&search, -900, score_of(&c, -960), &peak, &k,
                                  &top));
  CHECK(fabs(peak - 60) < 1);
}

static void test_after_scan_without_a_window_score_is_false(void) {
  ft_focus_search search;
  curve c;
  begin_crops_around_a_peak_at_60(&search, &c);
  double peak, k, top;
  CHECK(ft_check_focus_after_scan(&search, 0, 0, &peak, &k, &top) == false);
}

static void test_focus_width_k_keeps_95_percent_at_half_the_dof95(void) {
  const double dof = 651;
  double k = ft_get_focus_width_k(dof);
  CHECK_NEAR(exp(-k * (dof / 2) * (dof / 2)), 0.95, 1e-12);
}

static void test_without_a_reference_the_first_crops_flank_the_centre(void) {
  ft_focus_search search;
  int64_t first[2];
  ft_begin_focus_search(&search, 651, 500, 100, 1.0, 0, 1, 16000);
  CHECK(ft_get_first_focus_crops(&search, first) == 2);
  CHECK(first[0] == -400 && first[1] == 600);
}

static void test_first_side_0_counts_as_plus_1(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 0, 0, 0, 0, 16000);
  CHECK(search.first_side_plus_or_minus_1 == 1);
}

static void test_a_new_search_has_no_typical_score(void) {
  ft_focus_search search;
  ft_begin_focus_search(&search, 651, 500, 0, 0, 0, 1, 16000);
  CHECK(search.typical_in_focus_score_or_0 == 0);
}

static void test_found_is_described_as_empty_text(void) {
  CHECK(strcmp(ft_describe_search_why(FT_SEARCH_WHY_FOUND), "") == 0);
  CHECK(strcmp(ft_describe_search_why(FT_SEARCH_WHY_FLAT), "") != 0);
}

static void test_after_scan_false_leaves_the_outputs_untouched(void) {
  ft_focus_search search;
  curve c;
  begin_crops_around_a_peak_at_60(&search, &c);
  double peak = -7, k = -7, top = -7;
  CHECK(ft_check_focus_after_scan(&search, 0, 0, &peak, &k, &top) == false);
  CHECK(peak == -7 && k == -7 && top == -7);
}

int main(void) {
  test_search_on_simulated_curves();
  test_two_crops_find_the_ledger_sweeps_peaks();
  test_in_focus_at_the_prior_takes_one_crop();
  test_400_off_goes_the_shortfall_to_the_agreeing_place();
  test_400_off_the_other_way_the_second_crop_finds_agreement();
  test_a_crop_without_a_score_is_no_peak();
  test_flat_over_three_crops_spanning_2_dof95_is_no_peak();
  test_two_crops_both_without_grain_are_flat();
  test_one_zero_beside_a_sharper_crop_searches_on();
  test_tail_pair_under_half_the_typical_score_is_not_a_stop();
  test_tail_pair_without_a_typical_score_is_not_a_stop();
  test_tail_pair_near_a_typical_score_it_reaches_stops();
  test_rising_toward_the_reach_is_no_peak();
  test_still_rising_after_every_crop_allowed_is_no_peak();
  test_after_scan_check_finds_the_peak_from_window_and_crops();
  test_after_scan_window_to_one_side_uses_its_two_nearest_crops();
  test_after_scan_without_a_window_score_is_false();
  test_focus_width_k_keeps_95_percent_at_half_the_dof95();
  test_without_a_reference_the_first_crops_flank_the_centre();
  test_first_side_0_counts_as_plus_1();
  test_a_new_search_has_no_typical_score();
  test_found_is_described_as_empty_text();
  test_after_scan_false_leaves_the_outputs_untouched();
  return TEST_DONE();
}
