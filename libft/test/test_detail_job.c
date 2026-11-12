/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_detail_job: pinned to ft's old detail_window and detail_bytes
 * (values from the pre-split ftpoc code, characterization run,
 * 2026-11-11; the same code and flags, so exact ==). */
#include <string.h>

#include "ft_detail_job.h"
#include "ft_holder.h"
#include "ft_job.h"
#include "test/ftest.h"

/* the characterization run's detail job, verbatim */
static const char JOB[] =
  "[strip]\n"
  "holder = 24x217\n"
  "film = negative\n"
  "focus = shifted\n"
  "focus_offset = 0\n"
  "film_base = 0.2000 0.5000 0.8000\n"
  "detail = neg\n"
  "detail_fmt = dng\n"
  "detail_bw = off\n"
  "keep_raw = no\n"
  "ring_mb = 300\n"
  "\n"
  "[frame 1]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 3150\n"
  "bin = 1\n"
  "window = 4.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "pass = 1\n"
  "\n"
  "[frame 2]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 3150\n"
  "bin = 1\n"
  "window = 42.000 1.600 36.000 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "pass = 1\n";

int main(void) {
  static ft_job j;
  ft_err e;
  ft_crop_request q, fill;
  ft_detail_scan ds, zero;
  const ft_holder* h = ft_find_holder("24x217");
  CHECK(h != NULL);
  CHECK(ft_parse_job(&j, JOB, sizeof JOB - 1, &e) == 0);
  CHECK(j.frame_count == 2);
  memset(&fill, 0x5a, sizeof fill);
  memset(&zero, 0, sizeof zero);

  /* pass 0: no frame, q and ds untouched */
  memset(&ds, 0, sizeof ds);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_detail_window(&j, 0, h, &q, &ds) == -1);
  CHECK(memcmp(&q, &fill, sizeof q) == 0);
  CHECK(memcmp(&ds, &zero, sizeof ds) == 0);
  CHECK(ft_estimate_detail_bytes(&j, 0, &ds) == 0);

  /* pass 1: both frames, the whole bin-1 reach across */
  memset(&ds, 0, sizeof ds);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_detail_window(&j, 1, h, &q, &ds) == 0);
  CHECK(q.ppi == 3150);
  CHECK(q.x == 0.01);
  CHECK(q.y == 1);
  CHECK(q.w == 31.979999999999997);
  CHECK(q.h == 80);
  CHECK(q.bin == 1);
  CHECK(q.ccd == -1 && q.optic == -1);
  CHECK(q.focus_offset == 0);
  CHECK(q.ccd_only == 0);
  CHECK(q.keep == 0);
  CHECK(q.hold == 3000);
  CHECK(q.out == NULL);
  CHECK(ds.ppi == 3150);
  CHECK(ds.bin == 1);
  CHECK(ds.first_pixel == 1889);
  CHECK(ds.first_line == 124);
  CHECK(ds.pixel_count == 3966);
  CHECK(ds.line_count == 9921);
  CHECK(ft_estimate_detail_bytes(&j, 1, &ds) == 247726080);

  /* pass 2: no frame */
  memset(&ds, 0, sizeof ds);
  memset(&q, 0x5a, sizeof q);
  CHECK(ft_make_detail_window(&j, 2, h, &q, &ds) == -1);
  CHECK(memcmp(&q, &fill, sizeof q) == 0);
  CHECK(memcmp(&ds, &zero, sizeof ds) == 0);
  CHECK(ft_estimate_detail_bytes(&j, 2, &ds) == 0);
  return TEST_DONE();
}
