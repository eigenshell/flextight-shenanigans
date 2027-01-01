/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_holder.h"
#include "qx_film_shift.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define PREVIEW_ROWS 1200
#define PREVIEW_COLUMNS 666
#define PREVIEW_PPI 525.0
#define MM_PER_INCH 25.4
#define SCAN_PPI 2100
#define SCAN_PIXELS 1800
#define SCAN_FIRST_PIXEL 3000
#define SCAN_LINES 500
#define SCAN_START_MM 25.0
#define LINES_APART 2
#define LINES_GIVEN (SCAN_LINES / LINES_APART)
#define CALIBRATION_LINES 250
#define DARK_LINES 200
#define DARK 100
#define WHITE 60100
#define PLACE_TOLERANCE_MM 0.03

static float g_preview[PREVIEW_ROWS * PREVIEW_COLUMNS * 3];
static uint16_t g_scan[LINES_GIVEN * SCAN_PIXELS * 3];
static uint16_t g_calibration[CALIBRATION_LINES * SCAN_PIXELS * 3];
static ft_axes g_axes;
static uint32_t g_seed;

static double repeatable_uniform_0_to_1(void) {
  g_seed = g_seed * 1664525u + 1013904223u;
  return (g_seed >> 8) / 16777216.0;
}

static void develop_a_preview(bool is_blank) {
  g_seed = 7;
  for(size_t at = 0; at < PREVIEW_ROWS * PREVIEW_COLUMNS; at++) {
    float value =
      is_blank ? 0.5f : (float)(0.1 + 0.8 * repeatable_uniform_0_to_1());
    for(int c = 0; c < 3; c++) g_preview[at * 3 + c] = value;
  }
  g_axes.mm_per_line = MM_PER_INCH / PREVIEW_PPI;
  g_axes.line_0_centre_along_mm = g_axes.mm_per_line;
  g_axes.mm_per_pixel = MM_PER_INCH / PREVIEW_PPI;
  g_axes.pixel_0_centre_across_mm = -3.0;
}

static double get_scan_across_mm(int32_t pixel) {
  return ft_get_across_mm_from_ccd_pixel(
           ft_get_ccd_pixel_from_output(SCAN_FIRST_PIXEL, pixel, 1), SCAN_PPI,
           FT_DEFAULT_CCD_CENTRE_PIXEL) -
         ft_get_holder_across_offset_mm(ft_find_holder("24x217"));
}

static void scan_the_film_lying_later_by(double film_moved_mm) {
  for(int32_t line = 0; line < CALIBRATION_LINES; line++) {
    for(size_t at = 0; at < SCAN_PIXELS * 3; at++)
      g_calibration[(size_t)line * SCAN_PIXELS * 3 + at] =
        line < DARK_LINES ? DARK : WHITE;
  }
  double first_line = round(SCAN_START_MM / MM_PER_INCH * SCAN_PPI);
  for(int32_t given = 0; given < LINES_GIVEN; given++) {
    for(int c = 0; c < 3; c++) {
      double line = first_line +
                    given * LINES_APART +
                    (c - 1) * FT_CCD_ROW_SPACING_LINES_AT_BIN_1;
      double along = line * MM_PER_INCH / SCAN_PPI - film_moved_mm;
      long row =
        lround((along - g_axes.line_0_centre_along_mm) / g_axes.mm_per_line);
      for(int32_t pixel = 0; pixel < SCAN_PIXELS; pixel++) {
        long column =
          lround((get_scan_across_mm(pixel) - g_axes.pixel_0_centre_across_mm) /
                 g_axes.mm_per_pixel);
        bool is_on_film = row >= 0 &&
                          row < PREVIEW_ROWS &&
                          column >= 0 &&
                          column < PREVIEW_COLUMNS;
        float value =
          is_on_film ? g_preview[(row * PREVIEW_COLUMNS + column) * 3] : 0.5f;
        g_scan[((size_t)given * SCAN_PIXELS + (size_t)pixel) * 3 + (size_t)c] =
          (uint16_t)(DARK + value * (WHITE - DARK));
      }
    }
  }
}

static qx_film_shift measure(double last_shift_mm) {
  char meta[128];
  snprintf(meta, sizeof meta, "px=%d\nx=%d\ny=%ld\nppi=%d\nbin=1\n",
           SCAN_PIXELS, SCAN_FIRST_PIXEL,
           lround(SCAN_START_MM / MM_PER_INCH * SCAN_PPI), SCAN_PPI);
  qx_focus_raw_scan scan = {
    g_scan, sizeof g_scan, g_calibration, sizeof g_calibration, NULL,
    0,      meta,          strlen(meta)};
  qx_strip_view strip = {g_preview, PREVIEW_ROWS, PREVIEW_COLUMNS, &g_axes};
  ft_job_frame frame;
  memset(&frame, 0, sizeof frame);
  frame.across_start_mm = get_scan_across_mm(0);
  frame.across_width_mm =
    get_scan_across_mm(SCAN_PIXELS - 1) - get_scan_across_mm(0);
  qx_film_shift_question question = {
    &strip,        ft_find_holder("24x217"),   &frame, &scan, LINES_APART,
    last_shift_mm, FT_DEFAULT_CCD_CENTRE_PIXEL};
  qx_film_shift found;
  ft_err error = {""};
  CHECK(qx_film_shift_measure(&question, &found, &error) == 0);
  return found;
}

static void test_film_that_moved_is_found_where_it_lies(void) {
  static const double MOVED_MM[] = {0, 0.4, -0.3};
  develop_a_preview(false);
  for(size_t k = 0; k < sizeof MOVED_MM / sizeof *MOVED_MM; k++) {
    scan_the_film_lying_later_by(MOVED_MM[k]);
    qx_film_shift found = measure(0);
    CHECK(found.is_measured);
    CHECK_NEAR(found.shift_mm, MOVED_MM[k], PLACE_TOLERANCE_MM);
  }
}

static void test_a_shift_grows_from_the_last_one(void) {
  develop_a_preview(false);
  scan_the_film_lying_later_by(1.7);
  CHECK_NEAR(measure(1.55).shift_mm, 1.7, PLACE_TOLERANCE_MM);
}

static void test_one_frame_changes_the_shift_by_1_mm_at_most(void) {
  develop_a_preview(false);
  scan_the_film_lying_later_by(1.7);
  CHECK_NEAR(measure(0).shift_mm, QX_FILM_SHIFT_CHANGE_MAX_MM, 1e-9);
  scan_the_film_lying_later_by(-1.7);
  CHECK_NEAR(measure(0).shift_mm, -QX_FILM_SHIFT_CHANGE_MAX_MM, 1e-9);
}

static void test_another_picture_or_none_keeps_the_last_shift(void) {
  develop_a_preview(false);
  scan_the_film_lying_later_by(12);
  qx_film_shift other = measure(0.6);
  CHECK(other.is_measured == false && other.shift_mm == 0.6);
  develop_a_preview(true);
  scan_the_film_lying_later_by(0);
  qx_film_shift blank = measure(0.6);
  CHECK(blank.is_measured == false && blank.shift_mm == 0.6);
}

static void test_a_picture_that_repeats_keeps_the_last_shift(void) {
  develop_a_preview(false);
  size_t row_values = PREVIEW_COLUMNS * 3;
  for(size_t row = 30; row < PREVIEW_ROWS; row++)
    memcpy(g_preview + row * row_values, g_preview + (row - 30) * row_values,
           row_values * sizeof *g_preview);
  scan_the_film_lying_later_by(0.2);
  qx_film_shift found = measure(0.5);
  CHECK(found.match > QX_FILM_SHIFT_MATCH_MIN);
  CHECK(found.is_measured == false && found.shift_mm == 0.5);
}

static void test_frames_move_only_inside_the_holder(void) {
  ft_job* job = calloc(1, sizeof *job);
  const ft_holder* holder = ft_find_holder("24x217");
  job->frame_count = 3;
  for(uint32_t k = 0; k < 3; k++) job->frames[k].along_length_mm = 36;
  job->frames[0].along_start_mm = 0.5;
  job->frames[1].along_start_mm = 60;
  job->frames[2].along_start_mm = holder->end_mm - 36 - 0.4;
  qx_film_shift_move_frames(job, holder, 1.7);
  CHECK_NEAR(job->frames[0].along_start_mm, 2.2, 1e-9);
  CHECK_NEAR(job->frames[1].along_start_mm, 61.7, 1e-9);
  CHECK_NEAR(job->frames[2].along_start_mm, holder->end_mm - 36, 1e-9);
  qx_film_shift_move_frames(job, holder, -3);
  CHECK_NEAR(job->frames[0].along_start_mm, 0, 1e-9);
  CHECK_NEAR(job->frames[1].along_start_mm, 58.7, 1e-9);
  free(job);
}

static double read_shift_of_frame_7(const ft_job* job, double first_mm,
                                    double end_mm) {
  static const int FRAME_7[] = {7};
  long first_line = lround(first_mm / MM_PER_INCH * SCAN_PPI);
  long end_line = lround(end_mm / MM_PER_INCH * SCAN_PPI);
  char header[96];
  snprintf(header, sizeof header, "ppi=%d\nlines=%ld\ny=%ld\n", SCAN_PPI,
           end_line - first_line, first_line);
  return qx_film_shift_of_a_scan(job, ft_find_holder("24x217"), FRAME_7, 1,
                                 header, strlen(header));
}

static void test_a_scans_shift_is_read_from_the_lines_it_covers(void) {
  static const double A_LINE_MM = MM_PER_INCH / SCAN_PPI;
  ft_job* job = calloc(1, sizeof *job);
  job->frame_count = 2;
  for(uint32_t k = 0; k < 2; k++) {
    job->frames[k].number = 6 + k;
    job->frames[k].is_included = true;
    job->frames[k].output_ppi = SCAN_PPI;
    job->frames[k].across_width_mm = 24;
    job->frames[k].along_length_mm = 36;
  }
  job->frames[1].along_start_mm = 60;
  CHECK_NEAR(read_shift_of_frame_7(job, 58.7, 98.7), 0.7, A_LINE_MM);
  CHECK_NEAR(read_shift_of_frame_7(job, 57.6, 97.6), -0.4, A_LINE_MM);
  CHECK(read_shift_of_frame_7(job, 58, 98) == 0);
  job->frames[1].along_start_mm = 1;
  CHECK_NEAR(read_shift_of_frame_7(job, 0, 39.8), 0.8, A_LINE_MM);
  CHECK(read_shift_of_frame_7(job, 0, 39) == 0);
  CHECK(qx_film_shift_of_a_scan(job, ft_find_holder("24x217"), (int[]){7}, 1,
                                "", 0) == 0);
  free(job);
}

int main(void) {
  load_repo_holders();
  test_film_that_moved_is_found_where_it_lies();
  test_a_shift_grows_from_the_last_one();
  test_one_frame_changes_the_shift_by_1_mm_at_most();
  test_another_picture_or_none_keeps_the_last_shift();
  test_a_picture_that_repeats_keeps_the_last_shift();
  test_frames_move_only_inside_the_holder();
  test_a_scans_shift_is_read_from_the_lines_it_covers();
  return TEST_DONE();
}
