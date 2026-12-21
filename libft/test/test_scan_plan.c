/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_plan.h"
#include "ft_scan_plan.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define ONE_BRACKET_SECONDS \
  (FT_SCAN_FOCUS_BRACKET_CROPS * FT_SCAN_FOCUS_CROP_SECONDS)

static ft_scan_frame fr[FT_MAX_FRAMES_PER_STRIP];
static ft_scan_frame sel[FT_MAX_FRAMES_PER_STRIP];
static ft_scan_options o;
static ft_scan_estimate est, c[6];
static ft_err e;

static void make_strip(int n, ft_frame_type t, double first_along_mm,
                       double length_mm, double pitch_mm) {
  for(int i = 0; i < n; i++) {
    fr[i].job_frame_number = i + 1;
    fr[i].type = t;
    fr[i].along_start_mm = first_along_mm + pitch_mm * i;
    fr[i].length_mm = length_mm;
    fr[i].across_start_mm = 4.1;
    fr[i].width_mm = 24;
  }
}

static int select_all_but(int n, const int* skip_zero_terminated,
                          ft_scan_frame* out) {
  int m = 0;
  for(int i = 0; i < n; i++) {
    int drop = 0;
    for(int k = 0; skip_zero_terminated[k]; k++)
      drop |= (int)fr[i].job_frame_number == skip_zero_terminated[k];
    if(!drop) out[m++] = fr[i];
  }
  return m;
}

static double find_cheapest_by_every_partition(const ft_scan_frame* f, int n,
                                               const ft_scan_options* o,
                                               double ppi, int bin) {
  double best = HUGE_VAL;
  unsigned mask, lim = 1u << (n - 1);
  for(mask = 0; mask < lim; mask++) {
    double t = 0;
    int i, start = 0;
    for(i = 0; i < n; i++) {
      bool does_window_end_at_i = i == n - 1 || (mask >> i & 1);
      if(does_window_end_at_i) {
        double a = f[start].along_start_mm - o->window_end_margin_mm;
        double b =
          f[i].along_start_mm + f[i].length_mm + o->window_end_margin_mm;
        if(a < 0) a = 0;
        if(b > o->holder_scan_length_mm) b = o->holder_scan_length_mm;
        t += ft_estimate_scan_seconds(ppi, bin, b - a);
        start = i + 1;
      }
    }
    if(t < best) best = t;
  }
  return best;
}

static void setup_job_frame(ft_job* j, int i, ft_frame_type type,
                            double along_start_mm, double length_mm) {
  j->frames[i].number = (uint32_t)i + 1;
  j->frames[i].type = type;
  j->frames[i].along_start_mm = along_start_mm;
  j->frames[i].across_start_mm = 4;
  j->frames[i].along_length_mm = length_mm;
  j->frames[i].across_width_mm = 24;
}

static void test_default_options(void) {
  ft_init_scan_options(&o, ft_find_holder("24x217"));
  CHECK(o.target_long_side_pixels == 2000 &&
        o.window_end_margin_mm == 2.0 &&
        !o.every_frame_at_strip_ppi);
}

static void test_long_side_full_along_half_across_rounded_up(void) {
  make_strip(1, FT_FRAME_FULL, 4, 36, 38);
  CHECK_NEAR(ft_get_frame_long_side_mm(&fr[0], 0), 36, 1e-12);
  double ppi_1411_1_up = 1412;
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), ppi_1411_1_up, 1e-9);
  make_strip(1, FT_FRAME_HALF, 4, 18, 19);
  CHECK_NEAR(ft_get_frame_long_side_mm(&fr[0], 0), 24, 1e-12);
  double ppi_2116_7_up = 2117;
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), ppi_2116_7_up, 1e-9);
  o.every_frame_at_strip_ppi = 1;
  CHECK_NEAR(ft_get_frame_long_side_mm(&fr[0], 1), 36, 1e-12);
  double full_frames_ppi = 1412;
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), full_frames_ppi, 1e-9);
  o.every_frame_at_strip_ppi = 0;
}

static void test_every_type_at_the_strips_ppi_prices_alike(void) {
  o.every_frame_at_strip_ppi = 1;
  make_strip(1, FT_FRAME_FULL, 4, 36, 38);
  CHECK_NEAR(ft_get_frame_long_side_mm(&fr[0], 1), 36, 1e-12);
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), 1412, 1e-9);
  double cut_by_the_strips_end_mm = 20;
  make_strip(1, FT_FRAME_PARTIAL, 4, cut_by_the_strips_end_mm, 22);
  CHECK_NEAR(ft_get_frame_long_side_mm(&fr[0], 1), 36, 1e-12);
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), 1412, 1e-9);
  double merged_longer_than_36_mm = 72;
  make_strip(1, FT_FRAME_USER_EDITED, 4, merged_longer_than_36_mm, 74);
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), 1412, 1e-9);
  make_strip(1, FT_FRAME_HALF, 4, 18, 19);
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), 1412, 1e-9);
  o.every_frame_at_strip_ppi = 0;
  make_strip(1, FT_FRAME_USER_EDITED, 4, 72, 74);
  double own_long_side_705_6_up = 706;
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 1, &o), own_long_side_705_6_up, 1e-9);
}

static void test_plan_puts_every_type_at_one_ppi_strips_own_target(void) {
  ft_job j;
  double px[3] = {2000, 2000, 2000};
  memset(&j, 0, sizeof j);
  snprintf(j.holder_type, sizeof j.holder_type, "24x217");
  j.film = FT_FILM_NEGATIVE;
  j.focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  j.frame_count = 2;
  setup_job_frame(&j, 0, FT_FRAME_FULL, 4, 36);
  setup_job_frame(&j, 1, FT_FRAME_HALF, 43, 18);
  CHECK(ft_plan_scans(&j, px, 1, &ft_lens_default, ft_find_holder("24x217"),
                      &e) >= 1);
  CHECK(j.every_frame_at_strip_ppi == 1);
  CHECK(j.frames[0].is_included && j.frames[1].is_included);
  CHECK(j.frames[0].output_ppi == j.frames[1].output_ppi);
  CHECK(j.frames[0].bin_or_0_fastest == j.frames[1].bin_or_0_fastest);
  bool has_the_strips_own_target =
    j.frames[1].target_long_side_pixels_or_0 == 0;
  CHECK(has_the_strips_own_target);
  CHECK(j.target_long_side_pixels_or_0 == 2000);
}

static void test_same_size_neighbours_share_a_window_unless_probes_differ(
  void) {
  ft_job j;
  double px[2] = {2000, 2000};
  memset(&j, 0, sizeof j);
  snprintf(j.holder_type, sizeof j.holder_type, "24x217");
  j.film = FT_FILM_NEGATIVE;
  j.focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  j.frame_count = 2;
  for(int i = 0; i < 2; i++)
    setup_job_frame(&j, i, FT_FRAME_FULL, 4 + 38.0 * i, 36);
  CHECK(ft_plan_scans(&j, px, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == 1);
  CHECK(j.frames[0].scan_or_0 == j.frames[1].scan_or_0);
  for(int i = 0; i < 2; i++) j.frames[i].scan_or_0 = 0;
  j.frames[1].has_focus_probe_before_window = true;
  CHECK(ft_plan_scans(&j, px, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == 2);
  CHECK(j.frames[0].scan_or_0 != j.frames[1].scan_or_0);
  CHECK(j.frames[0].has_focus_probe_before_window == false &&
        j.frames[1].has_focus_probe_before_window == true);
}

static void test_each_probe_frame_is_a_run_of_its_own(void) {
  ft_job j;
  double px[2] = {2000, 2000};
  memset(&j, 0, sizeof j);
  snprintf(j.holder_type, sizeof j.holder_type, "24x217");
  j.film = FT_FILM_NEGATIVE;
  j.frame_count = 2;
  for(int i = 0; i < 2; i++) {
    setup_job_frame(&j, i, FT_FRAME_FULL, 4 + 38.0 * i, 36);
    j.frames[i].has_focus_probe_before_window = true;
  }
  CHECK(ft_plan_scans(&j, px, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == 2);
  CHECK(j.frames[0].scan_or_0 != j.frames[1].scan_or_0);
}

static void test_one_full_frame_one_window_margins_included_and_clipped(void) {
  make_strip(1, FT_FRAME_FULL, 4, 36, 38);
  CHECK(ft_estimate_scan(fr, 1, &o, 1500, 1, &ft_lens_default, &est, &e) == 0);
  CHECK(est.window_count == 1 &&
        est.windows[0].first_selected_frame == 0 &&
        est.windows[0].last_selected_frame == 0);
  CHECK_NEAR(est.windows[0].along_start_mm, 2, 1e-12);
  CHECK_NEAR(est.windows[0].along_length_mm, 40, 1e-12);
  double overhead_seconds = 10, calibration_lines = 250;
  double pixels_per_line = 7992, pixels_per_second = 84000.0;
  CHECK_NEAR(est.scan_seconds,
             overhead_seconds + (40 / 25.4 * 1500 + calibration_lines) *
                                  pixels_per_line /
                                  pixels_per_second,
             1e-9);
  CHECK_NEAR(est.scan_seconds, 258.5, 0.1);
  CHECK_NEAR(est.focus_seconds, ONE_BRACKET_SECONDS, 1e-12);
  CHECK_NEAR(est.total_seconds, est.scan_seconds + est.focus_seconds, 1e-12);
  CHECK_NEAR(est.relative_light,
             ft_estimate_relative_light(&ft_lens_default, 1500), 1e-12);
  make_strip(1, FT_FRAME_FULL, 1, 36, 38);
  CHECK(ft_estimate_scan(fr, 1, &o, 1500, 1, &ft_lens_default, &est, &e) == 0);
  CHECK_NEAR(est.windows[0].along_start_mm, 0, 1e-12);
  CHECK_NEAR(est.windows[0].along_length_mm, 39, 1e-12);
}

static void test_twelve_halves_without_2_and_7_take_three_windows(void) {
  static const int skip[] = {2, 7, 0};
  make_strip(12, FT_FRAME_HALF, 3, 18, 19);
  int n = select_all_but(12, skip, sel);
  CHECK(n == 10);
  CHECK(ft_estimate_scan(sel, n, &o, 1500, 1, &ft_lens_default, &est, &e) == 0);
  CHECK(est.window_count == 3);
  bool later_windows_carry_the_one_bracket =
    fabs(est.focus_seconds - ONE_BRACKET_SECONDS) < 1e-12;
  CHECK(later_windows_carry_the_one_bracket);
  CHECK(sel[est.windows[0].first_selected_frame].job_frame_number == 1 &&
        sel[est.windows[0].last_selected_frame].job_frame_number == 1);
  CHECK(sel[est.windows[1].first_selected_frame].job_frame_number == 3 &&
        sel[est.windows[1].last_selected_frame].job_frame_number == 6);
  CHECK(sel[est.windows[2].first_selected_frame].job_frame_number == 8 &&
        sel[est.windows[2].last_selected_frame].job_frame_number == 12);
  CHECK_NEAR(est.scan_seconds,
             find_cheapest_by_every_partition(sel, n, &o, 1500, 1), 1e-6);
  double one_pass_through_all_twelve =
    ft_estimate_scan_seconds(1500, 1, 12 * 19 - 1 + 4);
  CHECK(est.scan_seconds < one_pass_through_all_twelve);
}

static void test_touching_frames_stay_one_window(void) {
  make_strip(6, FT_FRAME_FULL, 4, 36, 38);
  CHECK(ft_estimate_scan(fr, 6, &o, 1500, 1, &ft_lens_default, &est, &e) == 0);
  CHECK(est.window_count == 1 &&
        est.windows[0].first_selected_frame == 0 &&
        est.windows[0].last_selected_frame == 5);
}

static void test_scan_split_equals_every_partition_on_random_selections(void) {
  srand(11);
  for(int k = 0; k < 300; k++) {
    static const struct {
      double ppi;
      int bin;
    } opt[] = {{1500, 1}, {1412, 2}, {1412, 4}, {2117, 1}};
    int which = k % 4;
    int n = 0;
    make_strip(12, k % 2 ? FT_FRAME_HALF : FT_FRAME_FULL, 3, k % 2 ? 18 : 36,
               k % 2 ? 19 : 38);
    for(int i = 0; i < (k % 2 ? 12 : 6); i++)
      if(rand() % 3) sel[n++] = fr[i];
    if(!n) continue;
    CHECK(ft_estimate_scan(sel, n, &o, opt[which].ppi, opt[which].bin,
                           &ft_lens_default, &est, &e) == 0);
    CHECK_NEAR(est.scan_seconds,
               find_cheapest_by_every_partition(sel, n, &o, opt[which].ppi,
                                                opt[which].bin),
               1e-6);
    CHECK(est.windows[0].first_selected_frame == 0 &&
          est.windows[est.window_count - 1].last_selected_frame ==
            (uint32_t)n - 1);
    for(int i = 1; i < (int)est.window_count; i++) {
      bool covers_every_frame_once_in_order =
        est.windows[i].first_selected_frame ==
        est.windows[i - 1].last_selected_frame + 1;
      CHECK(covers_every_frame_once_in_order);
    }
  }
}

static void test_full_frame_candidates_and_most_light(void) {
  make_strip(6, FT_FRAME_FULL, 4, 36, 38);
  int n = ft_find_scan_candidates(fr, 6, &o, &ft_lens_default, c, &e);
  CHECK(n == 4);
  CHECK(c[0].bin == 4 && c[1].bin == 3 && c[2].bin == 2 && c[3].bin == 1);
  CHECK_NEAR(c[0].ppi, 1412, 1e-9);
  CHECK_NEAR(c[2].ppi, 1412, 1e-9);
  CHECK_NEAR(c[3].ppi, 1500, 1e-9);
  for(int i = 0; i < n; i++) {
    uint32_t b[6];
    uint32_t nb = ft_find_bins_for_ppi(c[i].ppi, FT_SCALE_MAX_PPI, b);
    int is_a_bin_ft_plan_accepts = 0;
    while(nb--) is_a_bin_ft_plan_accepts |= (int32_t)b[nb] == c[i].bin;
    CHECK(is_a_bin_ft_plan_accepts);
    CHECK(i == 0 || c[i].relative_light >= c[i - 1].relative_light);
  }
  for(int i = 0; i < n; i++) {
    CHECK_NEAR(c[i].focus_seconds, ONE_BRACKET_SECONDS, 1e-9);
  }
  bool is_larger_bin_faster = c[0].scan_seconds < c[3].scan_seconds;
  CHECK(is_larger_bin_faster);
  int k = ft_pick_most_light(c, n);
  CHECK(c[k].bin == 1 && c[k].ppi == 1500);
  k = ft_pick_fastest(c, n);
  CHECK(c[k].bin == 4 && c[k].ppi == 1412);
}

static void test_half_frames_at_strip_ppi_get_the_full_frames_optics(void) {
  make_strip(12, FT_FRAME_HALF, 3, 18, 19);
  o.every_frame_at_strip_ppi = 1;
  int n = ft_find_scan_candidates(fr, 12, &o, &ft_lens_default, c, &e);
  int k = ft_pick_most_light(c, n);
  CHECK(c[k].bin == 1 && c[k].ppi == 1500);
  o.every_frame_at_strip_ppi = 0;
  n = ft_find_scan_candidates(fr, 12, &o, &ft_lens_default, c, &e);
  k = ft_pick_most_light(c, n);
  CHECK(c[k].bin == 1 && c[k].ppi == 2117);
}

static void test_mixed_full_and_half_frames_half_frames_set_the_ppi(void) {
  make_strip(2, FT_FRAME_FULL, 4, 36, 38);
  fr[2] = fr[1];
  fr[2].job_frame_number = 3;
  fr[2].type = FT_FRAME_HALF;
  fr[2].along_start_mm = 80;
  fr[2].length_mm = 18;
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 3, &o), 2117, 1e-9);
  o.every_frame_at_strip_ppi = 1;
  CHECK_NEAR(ft_get_scan_ppi_needed(fr, 3, &o), 1412, 1e-9);
  o.every_frame_at_strip_ppi = 0;
}

static void test_ties_in_light_go_to_the_faster_candidate(void) {
  memset(c, 0, 2 * sizeof c[0]);
  c[0].relative_light = c[1].relative_light = 4.4;
  c[0].total_seconds = 100;
  c[1].total_seconds = 90;
  CHECK(ft_pick_most_light(c, 2) == 1);
}

static void test_ties_in_time_go_to_the_brighter_candidate(void) {
  memset(c, 0, 2 * sizeof c[0]);
  c[0].total_seconds = c[1].total_seconds = 90;
  c[0].relative_light = 1;
  c[1].relative_light = 4.4;
  CHECK(ft_pick_fastest(c, 2) == 1);
}

static void test_a_fastest_frame_runs_alone_on_the_largest_bin(void) {
  ft_job j;
  double px[2] = {2000, 2000};
  memset(&j, 0, sizeof j);
  snprintf(j.holder_type, sizeof j.holder_type, "24x217");
  j.film = FT_FILM_NEGATIVE;
  j.frame_count = 2;
  for(int i = 0; i < 2; i++)
    setup_job_frame(&j, i, FT_FRAME_FULL, 4 + 38.0 * i, 36);
  j.frames[1].prefers_speed_over_dmax = true;
  CHECK(ft_plan_scans(&j, px, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == 2);
  CHECK(j.frames[0].scan_or_0 != j.frames[1].scan_or_0);
  CHECK(j.frames[0].bin_or_0_fastest == 1);
  CHECK(j.frames[1].bin_or_0_fastest == 4);
  CHECK(j.frames[1].prefers_speed_over_dmax == true);
  CHECK(ft_validate_job(&j, &ft_lens_default, &e) == 0);
}

static void setup_three_adjacent_frames(ft_job* j) {
  memset(j, 0, sizeof *j);
  snprintf(j->holder_type, sizeof j->holder_type, "24x217");
  j->film = FT_FILM_NEGATIVE;
  j->frame_count = 3;
  for(int i = 0; i < 3; i++)
    setup_job_frame(j, i, FT_FRAME_FULL, 4 + 38.0 * i, 36);
}

static void test_an_hdr_frame_scans_in_a_window_of_its_own(void) {
  ft_job j;
  double px[3] = {2000, 2000, 2000};
  setup_three_adjacent_frames(&j);
  CHECK(ft_plan_scans(&j, px, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == 1);
  setup_three_adjacent_frames(&j);
  j.frames[1].wants_hdr = true;
  CHECK(ft_plan_scans(&j, px, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == 3);
  CHECK(j.frames[0].scan_or_0 != j.frames[1].scan_or_0);
  CHECK(j.frames[1].scan_or_0 != j.frames[2].scan_or_0);
  CHECK(j.frames[1].wants_hdr == true);
  CHECK(ft_validate_job(&j, &ft_lens_default, &e) == 0);
}

static void make_twelve_half_frame_job(ft_job* j) {
  memset(j, 0, sizeof *j);
  strcpy(j->holder_type, "24x217");
  j->frame_count = 12;
  for(int i = 0; i < 12; i++) {
    setup_job_frame(j, i, FT_FRAME_HALF, 3 + 19.0 * i, 18);
    j->frames[i].is_included = 1;
    j->frames[i].output_ppi = 2000;
  }
}

static void test_plan_on_a_job_and_the_scans_windows(void) {
  uint32_t selected_count = 0;
  static ft_job j, s;
  double y0, len;
  make_twelve_half_frame_job(&j);
  j.frames[11].type = FT_FRAME_PARTIAL;
  for(int i = 0; i < 12; i++) {
    bool is_skipped = i == 1 || i == 6;
    if(is_skipped) continue;
    sel[selected_count].job_frame_number = j.frames[i].number;
    sel[selected_count].type = j.frames[i].type;
    sel[selected_count].along_start_mm = j.frames[i].along_start_mm;
    sel[selected_count].length_mm = j.frames[i].along_length_mm;
    sel[selected_count].across_start_mm = j.frames[i].across_start_mm;
    sel[selected_count].width_mm = j.frames[i].across_width_mm;
    selected_count++;
  }
  o.every_frame_at_strip_ppi = 1;
  int k =
    ft_find_scan_candidates(sel, selected_count, &o, &ft_lens_default, c, &e);
  k = ft_pick_most_light(c, k);
  double tg[FT_MAX_FRAMES_PER_STRIP];
  for(int i = 0; i < 12; i++) tg[i] = i == 1 || i == 6 ? 0 : 2000;
  CHECK(ft_plan_scans(&j, tg, 1, &ft_lens_default, o.holder, &e) == 3);
  CHECK(j.target_long_side_pixels_or_0 == 2000 &&
        j.every_frame_at_strip_ppi == 1);
  CHECK(!j.frames[1].is_included && j.frames[1].scan_or_0 == 0);
  CHECK(!j.frames[6].is_included && j.frames[6].scan_or_0 == 0);
  CHECK(j.frames[0].is_included && j.frames[0].scan_or_0 == 1);
  CHECK(j.frames[2].scan_or_0 == 2 && j.frames[5].scan_or_0 == 2);
  CHECK(j.frames[7].scan_or_0 == 3 && j.frames[11].scan_or_0 == 3);
  CHECK(j.frames[0].output_ppi == 1500 && j.frames[0].bin_or_0_fastest == 1);
  CHECK(ft_validate_job(&j, &ft_lens_default, &e) == 0);
  for(int i = 0; i < (int)c[k].window_count; i++) {
    CHECK(ft_get_scan_window(&j, i + 1, &o, &y0, &len) == 0);
    CHECK_NEAR(y0, c[k].windows[i].along_start_mm, 1e-12);
    CHECK_NEAR(len, c[k].windows[i].along_length_mm, 1e-12);
  }
  CHECK(ft_get_scan_window(&j, 4, &o, &y0, &len) == -1);
  o.every_frame_at_strip_ppi = 0;

  make_twelve_half_frame_job(&s);
  s.focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  s.shifted_focus_offset_steps = 700;
  CHECK(ft_plan_scans(&s, tg, 1, &ft_lens_default, o.holder, &e) == 3);
  CHECK(s.target_long_side_pixels_or_0 == j.target_long_side_pixels_or_0 &&
        s.every_frame_at_strip_ppi == j.every_frame_at_strip_ppi);
  bool is_measured_on_the_first_window =
    s.focus_mode == FT_FOCUS_PER_FRAME && s.shifted_focus_offset_steps == 0;
  CHECK(is_measured_on_the_first_window);
  for(int i = 0; i < 12; i++)
    CHECK(s.frames[i].is_included == j.frames[i].is_included &&
          s.frames[i].scan_or_0 == j.frames[i].scan_or_0 &&
          s.frames[i].output_ppi == j.frames[i].output_ppi &&
          s.frames[i].bin_or_0_fastest == j.frames[i].bin_or_0_fastest &&
          s.frames[i].target_long_side_pixels_or_0 == 0);
}

static void test_sizes_per_frame_runs_never_share_a_window(void) {
  static ft_job s;
  double tg[FT_MAX_FRAMES_PER_STRIP];
  make_twelve_half_frame_job(&s);
  s.frame_count = 5;
  for(int i = 0; i < 5; i++) {
    s.frames[i].type = FT_FRAME_FULL;
    s.frames[i].along_length_mm = 36;
    s.frames[i].along_start_mm = 4 + 38.0 * i;
  }
  tg[0] = tg[1] = FT_4MP_LONG_SIDE_PIXELS;
  tg[2] = FT_6MP_LONG_SIDE_PIXELS;
  double skipped = 0;
  tg[3] = skipped;
  tg[4] = FT_4MP_LONG_SIDE_PIXELS;
  int n =
    ft_plan_scans(&s, tg, 0, &ft_lens_default, ft_find_holder("24x217"), &e);
  CHECK(n >= 3);
  CHECK(s.target_long_side_pixels_or_0 == FT_4MP_LONG_SIDE_PIXELS &&
        s.every_frame_at_strip_ppi == 0);
  CHECK(s.frames[0].target_long_side_pixels_or_0 == 0 &&
        s.frames[1].target_long_side_pixels_or_0 == 0 &&
        s.frames[2].target_long_side_pixels_or_0 == FT_6MP_LONG_SIDE_PIXELS &&
        s.frames[4].target_long_side_pixels_or_0 == 0);
  CHECK(!s.frames[3].is_included &&
        s.frames[3].scan_or_0 == 0 &&
        s.frames[3].target_long_side_pixels_or_0 == 0);
  CHECK(s.frames[0].scan_or_0 >= 1 &&
        s.frames[1].scan_or_0 >= s.frames[0].scan_or_0);
  CHECK(s.frames[2].scan_or_0 > s.frames[1].scan_or_0 &&
        s.frames[4].scan_or_0 > s.frames[2].scan_or_0);
  CHECK(s.frames[2].output_ppi > s.frames[0].output_ppi);
  CHECK(ft_get_frame_target_long_side_pixels(&s, &s.frames[2]) ==
        FT_6MP_LONG_SIDE_PIXELS);
  CHECK(ft_get_frame_target_long_side_pixels(&s, &s.frames[4]) ==
        FT_4MP_LONG_SIDE_PIXELS);
  CHECK(ft_validate_job(&s, &ft_lens_default, &e) == 0);

  tg[0] = tg[1] = tg[4] = FT_6MP_LONG_SIDE_PIXELS;
  tg[2] = FT_4MP_LONG_SIDE_PIXELS;
  CHECK(ft_plan_scans(&s, tg, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) >= 3);
  bool is_the_smallest_size_the_strips_share =
    s.target_long_side_pixels_or_0 == FT_4MP_LONG_SIDE_PIXELS &&
    s.frames[2].target_long_side_pixels_or_0 == 0 &&
    s.frames[0].target_long_side_pixels_or_0 == FT_6MP_LONG_SIDE_PIXELS;
  CHECK(is_the_smallest_size_the_strips_share);

  for(int i = 0; i < 5; i++) tg[i] = 0;
  CHECK(ft_plan_scans(&s, tg, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == -1);
  CHECK(strcmp(e.message, "scan: no frames selected") == 0);
  tg[1] = 50;
  CHECK(ft_plan_scans(&s, tg, 0, &ft_lens_default, ft_find_holder("24x217"),
                      &e) == -1);
  CHECK(strcmp(e.message,
               "scan: frame 2: 50 px is out of range "
               "(100..20000)") == 0);
}

static void test_4mp_and_6mp_are_3_by_2_long_sides(void) {
  double pixels_4mp = FT_4MP_LONG_SIDE_PIXELS * FT_4MP_LONG_SIDE_PIXELS * 2 / 3;
  double pixels_6mp = FT_6MP_LONG_SIDE_PIXELS * FT_6MP_LONG_SIDE_PIXELS * 2 / 3;
  CHECK(fabs(pixels_4mp - 4e6) < 0.01 * 4e6);
  CHECK(fabs(pixels_6mp - 6e6) < 0.01 * 6e6);
}

static void test_estimate_refusals(void) {
  make_strip(2, FT_FRAME_FULL, 4, 36, 38);
  CHECK(ft_estimate_scan(fr, 0, &o, 1500, 1, &ft_lens_default, &est, &e) == -1);
  double optics_1000_below_focus_range = 1000;
  CHECK(ft_estimate_scan(fr, 2, &o, optics_1000_below_focus_range, 1,
                         &ft_lens_default, &est, &e) == -1);
  CHECK(strstr(e.message, "optics") != NULL);
  int bin_5_does_not_divide_12 = 5;
  CHECK(ft_estimate_scan(fr, 2, &o, 1500, bin_5_does_not_divide_12,
                         &ft_lens_default, &est, &e) == -1);
  sel[0] = fr[1];
  sel[1] = fr[0];
  CHECK(ft_estimate_scan(sel, 2, &o, 1500, 1, &ft_lens_default, &est, &e) ==
        -1);
  CHECK(strstr(e.message, "frame 1") != NULL);
  double past_the_holder_mm = 220;
  fr[1].along_start_mm = past_the_holder_mm;
  CHECK(ft_estimate_scan(fr, 2, &o, 1500, 1, &ft_lens_default, &est, &e) == -1);
  CHECK(strstr(e.message, "outside") != NULL);
  CHECK(ft_find_scan_candidates(fr, 0, &o, &ft_lens_default, c, &e) == -1);
}

static void test_full_partial_and_merged_frame_share_ppi_own_pixels(void) {
  ft_job j;
  double px[3] = {2000, 2000, 2000};
  memset(&j, 0, sizeof j);
  snprintf(j.holder_type, sizeof j.holder_type, "24x217");
  j.film = FT_FILM_NEGATIVE;
  j.focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  j.frame_count = 3;
  setup_job_frame(&j, 0, FT_FRAME_FULL, 4, 36);
  setup_job_frame(&j, 1, FT_FRAME_PARTIAL, 43, 20);
  setup_job_frame(&j, 2, FT_FRAME_USER_EDITED, 66, 72);
  CHECK(ft_plan_scans(&j, px, 1, &ft_lens_default, ft_find_holder("24x217"),
                      &e) >= 1);
  CHECK(j.every_frame_at_strip_ppi == 1);
  for(int i = 0; i < 3; i++) {
    CHECK(j.frames[i].is_included);
    CHECK(j.frames[i].output_ppi == j.frames[0].output_ppi);
    CHECK(j.frames[i].bin_or_0_fastest == j.frames[0].bin_or_0_fastest);
    CHECK(ft_get_frame_target_long_side_pixels(&j, &j.frames[i]) == 2000);
  }
  CHECK(ft_validate_job(&j, &ft_lens_default, &e) == 0);
}

static void make_one_6_cm_frame(double across_start_mm) {
  memset(fr, 0, sizeof fr[0]);
  fr[0].job_frame_number = 1;
  fr[0].type = FT_FRAME_USER_EDITED;
  fr[0].along_start_mm = 4;
  fr[0].length_mm = 56;
  fr[0].across_start_mm = across_start_mm;
  fr[0].width_mm = 56;
}

static ft_scan_options options_on_3x6x6_for_ppi(double ppi) {
  ft_scan_options six;
  ft_init_scan_options(&six, ft_find_holder("3x6x6"));
  six.target_long_side_pixels = ppi * 56 / 25.4;
  return six;
}

static void test_candidates_on_3x6x6_stop_at_its_ceiling(void) {
  make_one_6_cm_frame(0.8);
  ft_scan_options six = options_on_3x6x6_for_ppi(1730);
  CHECK(six.holder == ft_find_holder("3x6x6") &&
        six.holder_scan_length_mm == 188.5);
  int n = ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e);
  CHECK(n == 2 && c[0].bin == 2 && c[1].bin == 1);
  CHECK_NEAR(c[0].optical_scale_ppi, 3460, 1e-9);
  CHECK_NEAR(c[1].optical_scale_ppi, 1730, 1e-9);
  six = options_on_3x6x6_for_ppi(2450);
  n = ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e);
  CHECK(n == 1 && c[0].bin == 1 && c[0].ppi == 2450);
  six = options_on_3x6x6_for_ppi(4000);
  CHECK(ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e) == -1);
  CHECK(strcmp(e.message,
               "scan: 4000 ppi is over what 3x6x6 can scan (highest 3460 "
               "ppi)") == 0);
  CHECK(ft_estimate_scan(fr, 1, &six, 4000, 1, &ft_lens_default, &est, &e) ==
        -1);
  CHECK(strstr(e.message, "1500..3524") != NULL);
}

static void test_3x6x6_at_3524_keeps_a_frame_partly_off_the_ccd(void) {
  double first_mm, last_mm;
  ft_get_holder_ccd_reach_mm(ft_find_holder("3x6x6"), 3524, 1, &first_mm,
                             &last_mm);
  CHECK_NEAR(first_mm, 0.98, 0.01);
  make_one_6_cm_frame(0.8);
  ft_scan_options six = options_on_3x6x6_for_ppi(3524);
  CHECK(ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e) == 1);
  CHECK(c[0].ppi == 3524 && c[0].bin == 1);
  make_one_6_cm_frame(1.0);
  CHECK(ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e) == 1);
}

static void test_3000_ppi_frame_time(void) {
  make_one_6_cm_frame(0.8);
  ft_scan_options six = options_on_3x6x6_for_ppi(3000);
  CHECK(ft_estimate_scan(fr, 1, &six, 3000, 1, &ft_lens_default, &est, &e) ==
        0);
  CHECK_NEAR(est.windows[0].along_length_mm, 60, 1e-9);
  CHECK_NEAR(est.scan_seconds, 708, 8);
}

static void test_3x6x6_frame_off_the_ccd_says_so_not_over_the_holder(void) {
  make_one_6_cm_frame(0.2);
  ft_scan_options six = options_on_3x6x6_for_ppi(3460);
  CHECK(ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e) >= 1);
  fr[0].across_start_mm = 0;
  fr[0].width_mm = 0.3;
  CHECK(ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e) == -1);
  CHECK(strstr(e.message, "over what 3x6x6 can scan") == NULL);
  CHECK(strcmp(e.message,
               "scan: frame 1 at 0.0..0.3 mm is off the CCD at 3460 ppi "
               "(reach 0.45..59.12 mm)") == 0);
}

static void test_3x6x6_whole_width_frame_at_3460_is_planned(void) {
  make_one_6_cm_frame(0);
  fr[0].width_mm = 57.6;
  ft_scan_options six;
  ft_init_scan_options(&six, ft_find_holder("3x6x6"));
  six.target_long_side_pixels = 3460 * 57.6 / 25.4;
  int n = ft_find_scan_candidates(fr, 1, &six, &ft_lens_default, c, &e);
  CHECK(n >= 1);
  CHECK(n >= 1 && c[n - 1].bin == 1);
  CHECK(n >= 1 && c[n - 1].ppi >= 3460 && c[n - 1].ppi <= 3461);
}

int main(void) {
  load_repo_holders();
  test_default_options();
  test_long_side_full_along_half_across_rounded_up();
  test_every_type_at_the_strips_ppi_prices_alike();
  test_plan_puts_every_type_at_one_ppi_strips_own_target();
  test_same_size_neighbours_share_a_window_unless_probes_differ();
  test_each_probe_frame_is_a_run_of_its_own();
  test_one_full_frame_one_window_margins_included_and_clipped();
  test_twelve_halves_without_2_and_7_take_three_windows();
  test_touching_frames_stay_one_window();
  test_scan_split_equals_every_partition_on_random_selections();
  test_full_frame_candidates_and_most_light();
  test_half_frames_at_strip_ppi_get_the_full_frames_optics();
  test_mixed_full_and_half_frames_half_frames_set_the_ppi();
  test_ties_in_light_go_to_the_faster_candidate();
  test_ties_in_time_go_to_the_brighter_candidate();
  test_a_fastest_frame_runs_alone_on_the_largest_bin();
  test_an_hdr_frame_scans_in_a_window_of_its_own();
  test_plan_on_a_job_and_the_scans_windows();
  test_sizes_per_frame_runs_never_share_a_window();
  test_4mp_and_6mp_are_3_by_2_long_sides();
  test_estimate_refusals();
  test_full_partial_and_merged_frame_share_ppi_own_pixels();
  test_candidates_on_3x6x6_stop_at_its_ceiling();
  test_3x6x6_at_3524_keeps_a_frame_partly_off_the_ccd();
  test_3000_ppi_frame_time();
  test_3x6x6_frame_off_the_ccd_says_so_not_over_the_holder();
  test_3x6x6_whole_width_frame_at_3460_is_planned();
  return TEST_DONE();
}
