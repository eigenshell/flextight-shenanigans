/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_scan_request.h"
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
  CHECK(ft_make_scan_request(&j, h, 1, &q) == 0);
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
  CHECK(ft_make_scan_request(&j, h, 2, &q) == -1);
  CHECK(memcmp(&q, &untouched, sizeof q) == 0);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_scan_request(&j, h, 0, &q) == -1);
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

int main(void) {
  load_repo_holders();
  test_scan_focus_step_is_half_the_dof95_at_least_500();
  test_scan_request_of_scan_1_and_none_for_2_and_0();
  test_scan_is_todo_while_an_included_frame_is_not_done();
  return TEST_DONE();
}
