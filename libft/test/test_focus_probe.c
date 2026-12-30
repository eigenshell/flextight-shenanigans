/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_probe.h"
#include "test/ftest.h"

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

static uint32_t run_probe(const curve* c, double dof, int64_t step,
                          int64_t centre, double width_ratio, double noise,
                          double* miss_steps_or_nan) {
  ft_focus_probe probe;
  int64_t first[2];
  ft_begin_focus_probe(&probe, dof, step, centre, width_ratio, 0, 1, 16000);
  uint32_t n = ft_get_first_focus_crops(&probe, first);
  for(uint32_t i = 0; i < n; i++) {
    ft_add_focus_crop(&probe, first[i],
                      score_of(c, (double)first[i]) *
                        (1 + noise * standard_normal_box_muller()));
  }
  for(;;) {
    ft_focus_verdict d = ft_judge_focus_probe(&probe);
    switch(d.outcome) {
      case FT_PROBE_NEXT:
        ft_add_focus_crop(&probe, d.next_crop_offset_steps,
                          score_of(c, (double)d.next_crop_offset_steps) *
                            (1 + noise * standard_normal_box_muller()));
        break;
      case FT_PROBE_DONE:
        *miss_steps_or_nan = fabs(d.focus_peak_steps);
        return probe.crop_count;
      case FT_PROBE_NONE:
        *miss_steps_or_nan = NAN;
        return probe.crop_count;
    }
  }
}

static uint32_t seed_of_the_case_whatever_ran_before(double dof, double width,
                                                     double tail,
                                                     double error_steps,
                                                     int is_learned) {
  return (uint32_t)(dof * 7 +
                    width * 1000 +
                    tail * 100 +
                    error_steps +
                    is_learned * 31);
}

static void simulate_probes_with_the_prior_off_by(
  double dof, int64_t step, double width, double tail, double error_steps,
  int is_learned, double* mean_crops, double* worst_miss_in_dof95) {
  const int trials = 200;
  g_seed = seed_of_the_case_whatever_ran_before(dof, width, tail, error_steps,
                                                is_learned);
  curve c = {ft_get_focus_width_k(dof) * width, tail};
  double total = 0, worst = 0;
  for(int t = 0; t < trials; t++) {
    double ratio =
      is_learned ? width * (0.8 + 0.4 * repeatable_uniform_0_to_1()) : 0;
    int64_t centre = (int64_t)((t % 2 ? 1 : -1) * error_steps);
    double miss;
    total += run_probe(&c, dof, step, centre, ratio, 0.01, &miss);
    if(isnan(miss) || miss / dof > worst) worst = isnan(miss) ? 99 : miss / dof;
  }
  *mean_crops = total / trials;
  *worst_miss_in_dof95 = worst;
}

static void check_quarter_step_off_takes_3_crops(double mean_crops) {
  CHECK(mean_crops >= 3.0 && mean_crops <= 3.05);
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

static void test_probe_on_simulated_curves(void) {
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
        simulate_probes_with_the_prior_off_by(dof, step, widths[w], tails[w],
                                              step / 4.0, is_learned, &mean,
                                              &worst);
        check_quarter_step_off_takes_3_crops(mean);
        if(worst > worst_all) worst_all = worst;
        simulate_probes_with_the_prior_off_by(dof, step, widths[w], tails[w],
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

static void test_two_crops_go_on_toward_the_ledger_peaks_never_stop(void) {
  static const struct {
    double ppi;
    int64_t step;
    double score_at_minus_step, score_at_plus_step, five_crop_peak;
  } probes[] = {
    {1500, 2750, 0.0608, 0.0585, -518},  {1680, 2250, 0.0942, 0.0871, -823},
    {1674, 2300, 0.0747, 0.0806, 1485},  {1682, 2250, 0.1299, 0.1320, 213},
    {1678, 2300, 0.1430, 0.1509, 865},   {1500, 2750, 0.0870, 0.0819, -961},
    {1731, 2150, 0.0732, 0.0580, -2438},
  };
  for(size_t i = 0; i < sizeof probes / sizeof probes[0]; i++) {
    double dof =
      ft_estimate_depth_of_field95_steps(&ft_lens_default, probes[i].ppi, 1);
    ft_focus_probe probe;
    ft_begin_focus_probe(&probe, dof, probes[i].step, 0, 1.0, 0, 1, 16000);
    ft_add_focus_crop(&probe, -probes[i].step, probes[i].score_at_minus_step);
    ft_add_focus_crop(&probe, probes[i].step, probes[i].score_at_plus_step);
    ft_focus_verdict d = ft_judge_focus_probe(&probe);
    CHECK(d.outcome == FT_PROBE_NEXT);
    CHECK((d.next_crop_offset_steps > 0) == (probes[i].five_crop_peak > 0));
  }
}

static void test_frame_4_of_2026_12_08_peaks_where_its_three_crops_say(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 2498, 1800, -900, 0, 0, 1, 16000);
  ft_add_focus_crop(&probe, -2700, 0.0730);
  ft_add_focus_crop(&probe, -900, 0.1194);
  ft_add_focus_crop(&probe, 900, 0.0573);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_DONE);
  CHECK(fabs(d.focus_peak_steps - -1077) < 2);
  CHECK(fabs(d.in_focus_score_estimate - 0.1201) < 0.0002);
  double at_scan = ft_get_probe_curve_score(
    d.focus_peak_steps, d.in_focus_score_estimate, d.curve_k, -1077);
  CHECK(fabs(0.1159 / at_scan - 0.965) < 0.002);
}

static void test_every_peak_is_bracketed_by_three_crops(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  for(int64_t centre = -1000; centre <= 1000; centre += 125) {
    for(int learned = 0; learned < 2; learned++) {
      double miss;
      uint32_t crops =
        run_probe(&c, dof, 500, centre, learned ? 1.0 : 0, 0.0, &miss);
      CHECK(crops >= 3);
    }
  }
}

static void test_curve_score_at_the_peak_is_the_top_and_falls_away(void) {
  CHECK_NEAR(ft_get_probe_curve_score(-1077, 0.12, 1e-6, -1077), 0.12, 1e-12);
  CHECK(ft_get_probe_curve_score(-1077, 0.12, 1e-6, 0) < 0.12);
}

static void test_in_focus_at_the_prior_takes_one_crop(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_probe probe;
  int64_t first[2];
  ft_begin_focus_probe(&probe, dof, 500, 100, 1.0, 1.0, 1, 16000);
  CHECK(ft_get_first_focus_crops(&probe, first) == 1 && first[0] == 100);
  ft_add_focus_crop(&probe, 100, score_of(&c, 100) * 1.0);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_DONE && d.focus_peak_steps == 100);
}

static void test_400_off_goes_the_shortfall_to_the_agreeing_place(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, dof, 500, -400, 1.0, 1.0, 1, 16000);
  ft_add_focus_crop(&probe, -400, score_of(&c, -400));
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NEXT && d.next_crop_offset_steps == 0);
  ft_add_focus_crop(&probe, 0, score_of(&c, 0));
  d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_DONE && fabs(d.focus_peak_steps) < 1);
}

static void test_400_off_the_other_way_the_second_crop_finds_agreement(void) {
  const double dof = 651;
  curve c = {ft_get_focus_width_k(dof), 0};
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, dof, 500, 400, 1.0, 1.0, 1, 16000);
  ft_add_focus_crop(&probe, 400, score_of(&c, 400));
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NEXT && d.next_crop_offset_steps == 800);
  ft_add_focus_crop(&probe, 800, score_of(&c, 800));
  d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NEXT && llabs(d.next_crop_offset_steps) < 5);
  ft_add_focus_crop(&probe, d.next_crop_offset_steps,
                    score_of(&c, (double)d.next_crop_offset_steps));
  d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_DONE && fabs(d.focus_peak_steps) < 5);
}

static void test_a_crop_without_a_score_is_no_peak(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&probe, -500, 0.05);
  ft_add_focus_crop(&probe, 500, NAN);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_SCORE);
}

static void test_flat_over_three_crops_spanning_2_dof95_is_no_peak(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&probe, -500, 0.0500);
  ft_add_focus_crop(&probe, 500, 0.0501);
  ft_add_focus_crop(&probe, 1000, 0.0502);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_FLAT);
}

static void test_two_crops_both_without_grain_are_flat(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, -1199, 0, 0, 1, 16000);
  ft_add_focus_crop(&probe, -1699, 0);
  ft_add_focus_crop(&probe, -699, 0);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_FLAT);
}

static void test_one_zero_beside_a_sharper_crop_probes_on(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, 0, 0, 0, 1, 16000);
  ft_add_focus_crop(&probe, -500, 0);
  ft_add_focus_crop(&probe, 500, 0.05);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NEXT && d.next_crop_offset_steps > 500);
}

static void test_rising_toward_the_reach_is_no_peak(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, 1000, 0, 0, 1, 1600);
  ft_add_focus_crop(&probe, 500, 0.04);
  ft_add_focus_crop(&probe, 1500, 0.05);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_REACH);
}

static void test_still_rising_after_every_crop_allowed_is_no_peak(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, 0, 0, 0, 1, 1000000);
  for(int i = 0; i < FT_PROBE_CROPS_MAX; i++) {
    ft_add_focus_crop(&probe, i * 500, 0.04 + 0.01 * i);
  }
  CHECK(ft_add_focus_crop(&probe, 9999, 1.0) == false);
  ft_focus_verdict d = ft_judge_focus_probe(&probe);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_CROPS);
  CHECK(ft_describe_probe_why(FT_PROBE_WHY_FLAT)[0] != 0);
}

static void begin_single_pass(ft_focus_probe* probe, int64_t centre) {
  ft_begin_single_pass_focus_probe(probe, 1700, 1200, centre, 0, 16000);
}

static ft_focus_verdict judge_single_pass_crops(int64_t centre, int64_t low,
                                                const double* scores,
                                                uint32_t count) {
  ft_focus_probe probe;
  begin_single_pass(&probe, centre);
  for(uint32_t i = 0; i < count; i++) {
    ft_add_focus_crop(&probe, low + (int64_t)i * 1200, scores[i]);
  }
  return ft_judge_focus_probe(&probe);
}

static void test_single_pass_starts_with_3_crops_1200_apart(void) {
  ft_focus_probe probe;
  begin_single_pass(&probe, -900);
  int64_t first[FT_PROBE_SINGLE_PASS_FIRST_CROPS];
  ft_get_first_single_pass_focus_crops(&probe, first);
  CHECK(first[0] == 300 && first[1] == -900 && first[2] == -2100);
}

static void test_single_pass_takes_at_most_3_crops_more_at_an_end(void) {
  static const double RISING[] = {0.04, 0.05, 0.06, 0.07, 0.08, 0.09};
  for(uint32_t count = 3; count < FT_PROBE_SINGLE_PASS_CROPS_MAX; count++) {
    ft_focus_verdict d = judge_single_pass_crops(-900, -2100, RISING, count);
    CHECK(d.outcome == FT_PROBE_NEXT);
    CHECK(d.next_crop_offset_steps == -2100 + (int64_t)count * 1200);
  }
  ft_focus_verdict d = judge_single_pass_crops(-900, -2100, RISING,
                                               FT_PROBE_SINGLE_PASS_CROPS_MAX);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_CROPS);
  static const double FALLING[] = {0.09, 0.07, 0.05};
  d = judge_single_pass_crops(-900, -2100, FALLING, 3);
  CHECK(d.outcome == FT_PROBE_NEXT && d.next_crop_offset_steps == -3300);
}

static void test_single_pass_finds_no_focus_when_flat_or_far(void) {
  static const double FLAT[] = {0.0500, 0.0505, 0.0502};
  ft_focus_verdict d = judge_single_pass_crops(-900, -2100, FLAT, 3);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_FLAT);
  static const double PEAK[] = {0.05, 0.09, 0.06};
  d = judge_single_pass_crops(-800, 300, PEAK, 3);
  CHECK(d.outcome == FT_PROBE_DONE);
  d = judge_single_pass_crops(-1000, 300, PEAK, 3);
  CHECK(d.outcome == FT_PROBE_NONE && d.why_no_focus == FT_PROBE_WHY_FAR);
}

static void test_single_pass_measures_the_real_strip_as_the_trial_did(void) {
  static const struct {
    int64_t low;
    double scores[3], peak;
  } FRAMES[] = {{-2100, {0.060127, 0.104315, 0.084743}, -629},
                {-1850, {0.086254, 0.094587, 0.060523}, -1045},
                {-2250, {0.082141, 0.111027, 0.088612}, -964},
                {-2150, {0.049200, 0.074937, 0.054511}, -867}};
  for(size_t at = 0; at < sizeof FRAMES / sizeof FRAMES[0]; at++) {
    ft_focus_verdict d = judge_single_pass_crops(
      FRAMES[at].low + 1200, FRAMES[at].low, FRAMES[at].scores, 3);
    CHECK(d.outcome == FT_PROBE_DONE);
    CHECK(fabs(d.focus_peak_steps - FRAMES[at].peak) < 2);
  }
}

static void test_focus_width_k_keeps_95_percent_at_half_the_dof95(void) {
  const double dof = 651;
  double k = ft_get_focus_width_k(dof);
  CHECK_NEAR(exp(-k * (dof / 2) * (dof / 2)), 0.95, 1e-12);
}

static void test_without_a_reference_the_first_crops_flank_the_centre(void) {
  ft_focus_probe probe;
  int64_t first[2];
  ft_begin_focus_probe(&probe, 651, 500, 100, 1.0, 0, 1, 16000);
  CHECK(ft_get_first_focus_crops(&probe, first) == 2);
  CHECK(first[0] == -400 && first[1] == 600);
}

static void test_first_side_0_counts_as_plus_1(void) {
  ft_focus_probe probe;
  ft_begin_focus_probe(&probe, 651, 500, 0, 0, 0, 0, 16000);
  CHECK(probe.first_side_plus_or_minus_1 == 1);
}

static void test_found_is_described_as_empty_text(void) {
  CHECK(strcmp(ft_describe_probe_why(FT_PROBE_WHY_FOUND), "") == 0);
  CHECK(strcmp(ft_describe_probe_why(FT_PROBE_WHY_FLAT), "") != 0);
}

int main(void) {
  test_probe_on_simulated_curves();
  test_two_crops_go_on_toward_the_ledger_peaks_never_stop();
  test_frame_4_of_2026_12_08_peaks_where_its_three_crops_say();
  test_every_peak_is_bracketed_by_three_crops();
  test_curve_score_at_the_peak_is_the_top_and_falls_away();
  test_in_focus_at_the_prior_takes_one_crop();
  test_400_off_goes_the_shortfall_to_the_agreeing_place();
  test_400_off_the_other_way_the_second_crop_finds_agreement();
  test_a_crop_without_a_score_is_no_peak();
  test_flat_over_three_crops_spanning_2_dof95_is_no_peak();
  test_two_crops_both_without_grain_are_flat();
  test_one_zero_beside_a_sharper_crop_probes_on();
  test_rising_toward_the_reach_is_no_peak();
  test_still_rising_after_every_crop_allowed_is_no_peak();
  test_single_pass_starts_with_3_crops_1200_apart();
  test_single_pass_takes_at_most_3_crops_more_at_an_end();
  test_single_pass_finds_no_focus_when_flat_or_far();
  test_single_pass_measures_the_real_strip_as_the_trial_did();
  test_focus_width_k_keeps_95_percent_at_half_the_dof95();
  test_without_a_reference_the_first_crops_flank_the_centre();
  test_first_side_0_counts_as_plus_1();
  test_found_is_described_as_empty_text();
  return TEST_DONE();
}
