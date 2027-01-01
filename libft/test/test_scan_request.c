/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_scan_plan.h"
#include "ft_scan_request.h"
#include "ft_text.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

static const char PRE_SPLIT_FT_CHARACTERIZATION_JOB[] =
  "[strip]\n"
  "holder = 24x217\n"
  "film = negative\n"
  "focus = shifted\n"
  "focus_offset = 0\n"
  "target_px = 2450   # target: px on each frame's long side\n"
  "every_frame_at_strip_ppi = no\n"
  "\n"
  "[frame 1]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light): 3: 96 s 1.3x | 2: 138 "
  "s 2.1x | 1: 267 s 4.0x\n"
  "window = 4.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 1   # frames with one scan number are scanned together\n"
  "\n"
  "[frame 2]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light): 3: 96 s 1.3x | 2: 138 "
  "s 2.1x | 1: 267 s 4.0x\n"
  "window = 42.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 1   # frames with one scan number are scanned together\n"
  "\n"
  "[frame 3]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light): 3: 96 s 1.3x | 2: 138 "
  "s 2.1x | 1: 267 s 4.0x\n"
  "window = 80.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 1   # frames with one scan number are scanned together\n"
  "\n"
  "[frame 4]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light): 3: 96 s 1.3x | 2: 138 "
  "s 2.1x | 1: 267 s 4.0x\n"
  "window = 118.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 1   # frames with one scan number are scanned together\n"
  "\n"
  "[frame 5]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light): 3: 96 s 1.3x | 2: 138 "
  "s 2.1x | 1: 267 s 4.0x\n"
  "window = 156.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 1   # frames with one scan number are scanned together\n"
  "\n"
  "[frame 6]\n"
  "type = partial\n"
  "include = no\n"
  "ppi = 2000\n"
  "bin = 0   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 2000 ppi (time, light): 3: 68 s 1.1x | 2: 97 s "
  "1.8x | 1: 184 s 3.5x\n"
  "window = 194.000 1.600 20.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 0   # frames with one scan number are scanned together\n";

static ft_job j;

static void test_scan_focus_step_is_half_the_dof95_at_least_500(void) {
  const ft_lens* l = &ft_lens_default;
  CHECK(ft_estimate_depth_of_field95_steps(l, 0.5, 1) == 32376365740.75108);
  CHECK(ft_estimate_depth_of_field95_steps(l, 0.5, 3) == 97129097222.253235);
  CHECK(ft_get_scan_focus_step(l, 0.5, 3) == 48564548600);
  CHECK(ft_get_scan_focus_step(l, 0.5, 1) == 16188182850);
  CHECK(ft_estimate_depth_of_field95_steps(l, 1729, 1) == 4335.8762577112539);
  CHECK(ft_estimate_depth_of_field95_steps(l, 1729 * 3, 3) ==
        2531.1501458732873);
  CHECK(ft_get_scan_focus_step(l, 1729, 1) == 2150);
  CHECK(ft_get_scan_focus_step(l, 1729 * 3, 3) == 1250);
  CHECK(ft_get_single_pass_focus_step(l, 1729 * 3, 3) == 1250);
  CHECK(ft_get_single_pass_focus_step(l, 3460, 1) == 1200);
  CHECK(ft_get_single_pass_focus_step(l, 6300, 1) == 1200);
}

static void test_scan_request_of_scan_1_and_none_for_2_and_0(void) {
  ft_err e;
  ft_crop_request q, untouched;
  const ft_holder* h = ft_find_holder("24x217");
  CHECK(h != NULL);
  CHECK(ft_parse_job(&j, PRE_SPLIT_FT_CHARACTERIZATION_JOB,
                     sizeof PRE_SPLIT_FT_CHARACTERIZATION_JOB - 1, &e) == 0);
  CHECK(j.frame_count == 6);
  memset(&untouched, 0x5a, sizeof untouched);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_scan_request(&j, h, 1, FT_DEFAULT_CCD_CENTRE_PIXEL, &q) == 0);
  CHECK(q.ppi == 1729);
  CHECK(q.x_mm == 0.01);
  CHECK(q.y_mm == 2);
  CHECK(q.w_mm == 31.979999999999997);
  CHECK(q.h_mm == 192);
  CHECK(q.bin_or_0_fastest == 1);
  CHECK(q.ccd == -1 && q.optic == -1);
  CHECK(q.focus_offset == 0);
  CHECK(q.is_offset_on_ccd_only == 0);
  CHECK(q.keep == 0);
  CHECK(q.hold == 3000);
  CHECK(q.out == NULL);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_scan_request(&j, h, 2, FT_DEFAULT_CCD_CENTRE_PIXEL, &q) == -1);
  CHECK(memcmp(&q, &untouched, sizeof q) == 0);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_scan_request(&j, h, 0, FT_DEFAULT_CCD_CENTRE_PIXEL, &q) == -1);
  CHECK(memcmp(&q, &untouched, sizeof q) == 0);
}

static void test_scan_is_todo_while_an_included_frame_is_not_done(void) {
  int i;
  CHECK(ft_get_scan_todo(&j, 1) == 1);
  CHECK(ft_get_scan_todo(&j, 2) == 0);
  CHECK(ft_get_scan_todo(&j, 0) == 0);
  j.frames[0].was_scanned = 1;
  CHECK(ft_get_scan_todo(&j, 1) == 1);
  for(i = 0; i < (int)j.frame_count; i++) j.frames[i].was_scanned = 1;
  CHECK(ft_get_scan_todo(&j, 1) == 0);
}

static void make_3x6x6_job_at(double ppi) {
  memset(&j, 0, sizeof j);
  strcpy(j.holder_type, "3x6x6");
  j.target_long_side_pixels_or_0 = 2000;
  j.frame_count = 1;
  j.frames[0].number = 1;
  j.frames[0].type = FT_FRAME_USER_EDITED;
  j.frames[0].is_included = true;
  j.frames[0].scan_or_0 = 1;
  j.frames[0].output_ppi = ppi;
  j.frames[0].bin_or_0_fastest = 1;
  j.frames[0].along_start_mm = 10;
  j.frames[0].along_length_mm = 56;
  j.frames[0].across_start_mm = 0.8;
  j.frames[0].across_width_mm = 56;
}

static void test_3x6x6_request_cuts_across_to_the_holder_and_the_reach(void) {
  ft_crop_request q;
  const ft_holder* h = ft_find_holder("3x6x6");
  make_3x6x6_job_at(3460);
  CHECK(ft_make_scan_request(&j, h, 1, FT_DEFAULT_CCD_CENTRE_PIXEL, &q) == 0);
  CHECK(q.ppi == 3460 && q.bin_or_0_fastest == 1);
  CHECK_NEAR(q.x_mm, 0.379, 0.002);
  CHECK_NEAR(q.w_mm, 57.211, 0.002);
  CHECK_NEAR(q.y_mm, 8, 1e-9);
  CHECK_NEAR(q.h_mm, 60, 1e-9);
  make_3x6x6_job_at(3000);
  CHECK(ft_make_scan_request(&j, h, 1, FT_DEFAULT_CCD_CENTRE_PIXEL, &q) == 0);
  CHECK_NEAR(q.x_mm, 0.010, 0.002);
  CHECK_NEAR(q.w_mm, 57.580, 0.002);
}

static void test_24x217_frame_at_half_a_mm_plans_at_6300_cut_to_the_reach(
  void) {
  ft_err e;
  ft_crop_request q;
  char said[160];
  ft_text_buffer say = {said, sizeof said, 0};
  const ft_holder* h = ft_find_holder("24x217");
  double target_px[1] = {8929};
  memset(&j, 0, sizeof j);
  strcpy(j.holder_type, "24x217");
  j.frame_count = 1;
  j.next_frame_number = 2;
  j.frames[0].number = 1;
  j.frames[0].type = FT_FRAME_FULL;
  j.frames[0].along_start_mm = 10;
  j.frames[0].along_length_mm = 36;
  j.frames[0].across_start_mm = 0.5;
  j.frames[0].across_width_mm = 24;
  CHECK(ft_plan_scans(&j, target_px, false, &ft_lens_default, h, &e) == 1);
  CHECK(j.frames[0].is_included && j.frames[0].output_ppi == 6300);
  CHECK(j.frames[0].bin_or_0_fastest == 1);
  CHECK(ft_make_scan_request(&j, h, 1, FT_DEFAULT_CCD_CENTRE_PIXEL, &q) == 0);
  CHECK(q.ppi == 6300 && q.bin_or_0_fastest == 1);
  CHECK_NEAR(q.x_mm, 0.816, 0.002);
  CHECK(ft_say_frame_cut_by_the_ccd(&j.frames[0], h,
                                    FT_DEFAULT_CCD_CENTRE_PIXEL, &say));
  CHECK(strcmp(said,
               "scan: frame 1 at 0.5..24.5 mm: 0.31 mm at the near edge is "
               "past the CCD at 6300 ppi") == 0);
  j.frames[0].across_start_mm = 4;
  say.length = 0;
  said[0] = '\0';
  CHECK(ft_say_frame_cut_by_the_ccd(
          &j.frames[0], h, FT_DEFAULT_CCD_CENTRE_PIXEL, &say) == false);
  CHECK(said[0] == '\0');
}

static void test_3x6x6_whole_width_frame_says_the_near_edge_cut(void) {
  char said[160];
  ft_text_buffer say = {said, sizeof said, 0};
  const ft_holder* h = ft_find_holder("3x6x6");
  make_3x6x6_job_at(3461);
  j.frames[0].across_start_mm = 0;
  j.frames[0].across_width_mm = 57.6;
  CHECK(ft_say_frame_cut_by_the_ccd(&j.frames[0], h,
                                    FT_DEFAULT_CCD_CENTRE_PIXEL, &say));
  CHECK(strcmp(said,
               "scan: frame 1 at 0.0..57.6 mm: 0.38 mm at the near edge is "
               "past the CCD at 3461 ppi") == 0);
}

int main(void) {
  load_repo_holders();
  test_scan_focus_step_is_half_the_dof95_at_least_500();
  test_scan_request_of_scan_1_and_none_for_2_and_0();
  test_scan_is_todo_while_an_included_frame_is_not_done();
  test_3x6x6_request_cuts_across_to_the_holder_and_the_reach();
  test_24x217_frame_at_half_a_mm_plans_at_6300_cut_to_the_reach();
  test_3x6x6_whole_width_frame_says_the_near_edge_cut();
  return TEST_DONE();
}
