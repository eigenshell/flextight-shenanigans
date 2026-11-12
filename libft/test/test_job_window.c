/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_job_window: pinned to ft's old crop_reach, focus_span, job_window
 * and frame_focus_base (values from the pre-split ftpoc code,
 * characterization run, 2026-11-11; the same code and flags, so exact
 * ==). */
#include <string.h>

#include "ft_holder.h"
#include "ft_job.h"
#include "ft_job_window.h"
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

/* q as the old code filled it (the characterization run) */
static void check_q(const ft_crop_request* q, double ppi, double x, double y,
                    double w, double h, int bin, long off) {
  CHECK(q->ppi == ppi);
  CHECK(q->x == x);
  CHECK(q->y == y);
  CHECK(q->w == w);
  CHECK(q->h == h);
  CHECK(q->bin == bin);
  CHECK(q->ccd == -1 && q->optic == -1);
  CHECK(q->focus_offset == off);
  CHECK(q->ccd_only == 0);
  CHECK(q->keep == 0);
  CHECK(q->hold == 3000);
  CHECK(q->out == NULL);
}

int main(void) {
  double lo, hi;
  /* ft_get_crop_reach: the CCD's reach, clipped to 0..FT_CROP_X_MAX_MM */
  CHECK(ft_get_crop_reach(3150, &lo, &hi) == 0);
  CHECK(lo == 0.80110793650793721 && hi == 32);
  CHECK(ft_get_crop_reach(6300, &lo, &hi) == 0);
  CHECK(lo == 0.80110793650793721 && hi == 32);
  CHECK(ft_get_crop_reach(525, &lo, &hi) == 0);
  CHECK(lo == 0.80110793650793721 && hi == 32);
  CHECK(ft_get_crop_reach(1729, &lo, &hi) == 0);
  CHECK(lo == 0 && hi == 32);
  lo = hi = -7;
  CHECK(ft_get_crop_reach(7000, &lo, &hi) == -1);
  CHECK(lo == -7 && hi == -7);

  /* ft_get_focus_span */
  CHECK(ft_get_focus_span(3150, 2.0, 30.0, &lo, &hi) == 0);
  CHECK(lo == 2 && hi == 30);
  lo = hi = -7;
  CHECK(ft_get_focus_span(3150, 10.0, 10.5, &lo, &hi) == FT_FOCUS_NO_PEAK);
  CHECK(FT_FOCUS_NO_PEAK == 2);
  CHECK(lo == -7 && hi == -7);
  CHECK(ft_get_focus_span(7000, 2.0, 30.0, &lo, &hi) == FT_FOCUS_NO_PEAK);

  /* ft_make_job_window and ft_get_frame_focus_base on share.job */
  {
    static ft_job j;
    ft_err e;
    ft_crop_request q;
    const ft_holder* h = ft_find_holder("24x217");
    CHECK(h != NULL);
    CHECK(ft_parse_job(&j, JOB, sizeof JOB - 1, &e) == 0);
    CHECK(j.frame_count == 6);
    memset(&q, 0x5a, sizeof q);
    ft_make_job_window(&j.frames[0], h, 0, &q);
    check_q(&q, 1729, 1.3, 3.7000000000000002, 25, 36.599999999999994, 1, 0);
    memset(&q, 0x5a, sizeof q);
    ft_make_job_window(&j.frames[1], h, 1500, &q);
    check_q(&q, 1729, 1.3, 41.700000000000003, 25, 36.599999999999994, 1, 1500);
    memset(&q, 0x5a, sizeof q);
    ft_make_job_window(&j.frames[5], h, -300, &q);
    check_q(&q, 2000, 1.3, 193.69999999999999, 25, 20.600000000000023, 0, -300);
    {
      /* tilted and past the edges: clipped to the reach and the holder */
      ft_job_frame fr = j.frames[0];
      fr.tilt_degrees = 1.5;
      fr.across_start_mm = 0.2;
      fr.width_mm = 31.9;
      fr.along_start_mm = 0.1;
      fr.length_mm = 230.5;
      memset(&q, 0x5a, sizeof q);
      ft_make_job_window(&fr, h, 7, &q);
      check_q(&q, 1729, 0.01, 0, 32.090000000000003, 231, 1, 7);
      /* an unusable ppi: the holder's reach (crop_check refuses it) */
      fr = j.frames[0];
      fr.ppi = 7000;
      memset(&q, 0x5a, sizeof q);
      ft_make_job_window(&fr, h, 0, &q);
      check_q(&q, 7000, 1.3, 3.7000000000000002, 25, 36.599999999999994, 1, 0);
    }
    CHECK(ft_get_frame_focus_base(&j, &j.frames[0]) == 0);
    j.focus_offset_steps = 1234;
    CHECK(ft_get_frame_focus_base(&j, &j.frames[0]) == 1234);
    j.frames[0].focus_offset_steps = -567;
    CHECK(ft_get_frame_focus_base(&j, &j.frames[0]) == -567);
  }
  return TEST_DONE();
}
