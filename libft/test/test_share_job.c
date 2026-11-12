/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_share_job: pinned to ft's old share_request, group_todo,
 * focus_dof95 and share_focus_step (values from the pre-split ftpoc
 * code, characterization run, 2026-11-11; the same code and flags, so
 * exact ==). */
#include <string.h>

#include "ft_focus.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "ft_share_job.h"
#include "test/ftest.h"

/* the characterization run's share job, verbatim */
static const char JOB[] =
  "[strip]\n"
  "holder = 24x217\n"
  "film = negative\n"
  "focus = shifted\n"
  "focus_offset = 0\n"
  "share = 2450   # scan to share: px on each frame's long side\n"
  "hf_half_res = no\n"
  "\n"
  "[frame 1]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light, Dmax~): 3: 96 s 1.3x 3.11 | 2: 138 "
  "s 2.1x 3.32 | 1: 267 s 4.0x 3.60\n"
  "window = 4.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 1   # window: frames of one group scan together\n"
  "\n"
  "[frame 2]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light, Dmax~): 3: 96 s 1.3x 3.11 | 2: 138 "
  "s 2.1x 3.32 | 1: 267 s 4.0x 3.60\n"
  "window = 42.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 1   # window: frames of one group scan together\n"
  "\n"
  "[frame 3]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light, Dmax~): 3: 96 s 1.3x 3.11 | 2: 138 "
  "s 2.1x 3.32 | 1: 267 s 4.0x 3.60\n"
  "window = 80.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 1   # window: frames of one group scan together\n"
  "\n"
  "[frame 4]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light, Dmax~): 3: 96 s 1.3x 3.11 | 2: 138 "
  "s 2.1x 3.32 | 1: 267 s 4.0x 3.60\n"
  "window = 118.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 1   # window: frames of one group scan together\n"
  "\n"
  "[frame 5]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729\n"
  "bin = 1   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729 ppi (time, light, Dmax~): 3: 96 s 1.3x 3.11 | 2: 138 "
  "s 2.1x 3.32 | 1: 267 s 4.0x 3.60\n"
  "window = 156.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 1   # window: frames of one group scan together\n"
  "\n"
  "[frame 6]\n"
  "type = partial\n"
  "include = no\n"
  "ppi = 2000\n"
  "bin = 0   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 2000 ppi (time, light, Dmax~): 3: 68 s 1.1x 3.03 | 2: 97 s "
  "1.8x 3.25 | 1: 184 s 3.5x 3.55\n"
  "window = 194.000 1.600 20.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 0   # window: frames of one group scan together\n";

int main(void) {
  static ft_job j;
  ft_err e;
  ft_crop_request q, fill;
  const ft_lens* l = &ft_lens_default;
  const ft_holder* h = ft_find_holder("24x217");
  int i;

  /* ft_get_focus_dof95, ft_get_share_focus_step on the default lens */
  CHECK(ft_get_focus_dof95(l, 0.5, 1) == 32376365740.75108);
  CHECK(ft_get_focus_dof95(l, 0.5, 3) == 97129097222.253235);
  CHECK(ft_get_share_focus_step(l, 0.5, 3) == 48564548600);
  CHECK(ft_get_share_focus_step(l, 0.5, 1) == 16188182850);
  CHECK(ft_get_focus_dof95(l, 1729, 1) == 4335.8762577112539);
  CHECK(ft_get_focus_dof95(l, 1729 * 3, 3) == 2531.1501458732873);
  CHECK(ft_get_share_focus_step(l, 1729, 1) == 2150);
  CHECK(ft_get_share_focus_step(l, 1729 * 3, 3) == 1250);

  CHECK(h != NULL);
  CHECK(ft_parse_job(&j, JOB, sizeof JOB - 1, &e) == 0);
  CHECK(j.frame_count == 6);
  memset(&fill, 0x5a, sizeof fill);

  /* ft_make_share_request: group 1's window; 2 and 0 have no frame */
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_share_request(&j, h, 1, &q) == 0);
  CHECK(q.ppi == 1729);
  CHECK(q.x == 0.01);
  CHECK(q.y == 2);
  CHECK(q.w == 31.979999999999997);
  CHECK(q.h == 192);
  CHECK(q.bin == 1);
  CHECK(q.ccd == -1 && q.optic == -1);
  CHECK(q.focus_offset == 0);
  CHECK(q.ccd_only == 0);
  CHECK(q.keep == 0);
  CHECK(q.hold == 3000);
  CHECK(q.out == NULL);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_share_request(&j, h, 2, &q) == -1);
  CHECK(memcmp(&q, &fill, sizeof q) == 0);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_share_request(&j, h, 0, &q) == -1);
  CHECK(memcmp(&q, &fill, sizeof q) == 0);

  /* ft_get_group_todo */
  CHECK(ft_get_group_todo(&j, 1) == 1);
  CHECK(ft_get_group_todo(&j, 2) == 0);
  CHECK(ft_get_group_todo(&j, 0) == 0);
  j.frames[0].is_done = 1;
  CHECK(ft_get_group_todo(&j, 1) == 1);
  for(i = 0; i < (int)j.frame_count; i++) j.frames[i].is_done = 1;
  CHECK(ft_get_group_todo(&j, 1) == 0);
  return TEST_DONE();
}
