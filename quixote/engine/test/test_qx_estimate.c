/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "ft_plan.h"
#include "ft_scan_plan.h"
#include "ft_scan_time.h"
#include "qx_estimate.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define PIXELS 40
#define LINES 40
#define DENSE 0.0005f
#define CLEAR 0.5f
#define WINDOW_PPI 2000
#define BIN_TO_THE_MEASURED_SCALE 1
#define WINDOW_ONE_INCH_WIDE_MM 25.4
#define TWO_FOCUS_CROPS 2

static float rows[PIXELS * LINES * 3];
static ft_dmax_table table;
static const ft_axes ONE_MM_A_PIXEL = {0, 1, 0, 1};

static void fill(float value) {
  for(size_t index = 0; index < sizeof rows / sizeof rows[0]; index++)
    rows[index] = value;
}

static void measure_one_row(void) {
  memset(&table, 0, sizeof table);
  ft_dmax_measure* row = &table.rows[0];
  row->optical_scale_ppi = WINDOW_PPI * BIN_TO_THE_MEASURED_SCALE;
  for(int channel = 0; channel < 3; channel++) {
    row->mean_dark_dn[channel] = 330;
    row->mean_white_minus_dark_dn[channel] = 4000;
    row->read_noise_sigma_dn[channel] = 3;
    row->dmax[channel] = 3;
  }
  table.count = 1;
}

static ft_job_frame frame_at(double along_mm, bool wants_hdr) {
  ft_job_frame frame;
  memset(&frame, 0, sizeof frame);
  frame.along_start_mm = along_mm;
  frame.across_start_mm = 10;
  frame.along_length_mm = 20;
  frame.across_width_mm = 20;
  frame.wants_hdr = wants_hdr;
  return frame;
}

static ft_crop_request window_of(const ft_job_frame* frame) {
  ft_crop_request request;
  memset(&request, 0, sizeof request);
  request.ppi = WINDOW_PPI;
  request.bin_or_0_fastest = BIN_TO_THE_MEASURED_SCALE;
  request.w_mm = WINDOW_ONE_INCH_WIDE_MM;
  request.y_mm = frame->along_start_mm - FT_SCAN_CREEP_MARGIN_ALONG_MM;
  request.h_mm = frame->along_length_mm + 2 * FT_SCAN_CREEP_MARGIN_ALONG_MM;
  return request;
}

static qx_frame_estimate estimate(const ft_job_frame* frame,
                                  uint32_t focus_crop_count) {
  qx_strip_view strip = {rows, LINES, PIXELS, &ONE_MM_A_PIXEL};
  ft_crop_request request = window_of(frame);
  return qx_estimate_frame(&strip, &table, &ft_lens_default, frame, &request,
                           NULL, focus_crop_count);
}

static void test_a_solo_frame_is_timed_over_its_whole_window(void) {
  measure_one_row();
  fill(CLEAR);
  ft_job_frame frame = frame_at(10, false);
  ft_crop_request request = window_of(&frame);
  ft_frame_time_inputs window = {request.ppi,
                                 BIN_TO_THE_MEASURED_SCALE,
                                 request.h_mm,
                                 qx_get_window_pixels_per_line(&request),
                                 FT_EXPOSURE_STOCK_X100,
                                 0,
                                 NULL};
  double window_seconds = 0;
  ft_err error;
  CHECK(ft_estimate_frame_seconds(&window, &window_seconds, &error) == 0);
  qx_frame_estimate solo = estimate(&frame, 0);
  CHECK(solo.is_seconds_known);
  CHECK(fabs(solo.seconds - window_seconds) < 1e-9);
}

static void test_a_shared_frame_is_timed_as_if_on_its_own(void) {
  measure_one_row();
  fill(CLEAR);
  ft_job_frame frame = frame_at(10, false);
  ft_crop_request shared = window_of(&frame);
  shared.y_mm -= frame.along_length_mm;
  shared.h_mm += 2 * frame.along_length_mm;
  qx_strip_view strip = {rows, LINES, PIXELS, &ONE_MM_A_PIXEL};
  qx_frame_estimate in_the_group = qx_estimate_frame(
    &strip, &table, &ft_lens_default, &frame, &shared, NULL, 0);
  qx_frame_estimate solo = estimate(&frame, 0);
  CHECK(in_the_group.is_seconds_known && solo.is_seconds_known);
  CHECK(fabs(in_the_group.seconds - solo.seconds) < 1e-9);
}

static void test_a_dense_frame_takes_longer_with_hdr(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame stock = frame_at(10, false);
  ft_job_frame hdr = frame_at(10, true);
  qx_frame_estimate without = estimate(&stock, 0);
  qx_frame_estimate with = estimate(&hdr, 0);
  CHECK(without.is_seconds_known && with.is_seconds_known);
  CHECK(with.exposure.verdict == QX_HDR_USABLE);
  CHECK(with.exposure.exposure_x100 > FT_EXPOSURE_STOCK_X100);
  CHECK(with.seconds > without.seconds);
}

static void test_focus_crops_add_their_seconds(void) {
  measure_one_row();
  fill(CLEAR);
  ft_job_frame frame = frame_at(10, false);
  qx_frame_estimate plain = estimate(&frame, 0);
  qx_frame_estimate searched = estimate(&frame, TWO_FOCUS_CROPS);
  CHECK(plain.is_seconds_known && searched.is_seconds_known);
  CHECK(fabs(searched.seconds -
             plain.seconds -
             TWO_FOCUS_CROPS * FT_SCAN_FOCUS_CROP_SECONDS) < 1e-9);
}

static void test_a_frame_off_the_preview_has_no_seconds(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame frame = frame_at(LINES + 5, false);
  qx_frame_estimate off = estimate(&frame, 0);
  CHECK(off.is_seconds_known == false);
  CHECK(off.exposure.verdict == QX_HDR_NO_PREVIEW);
}

static void test_hdr_without_its_exposure_has_no_seconds(void) {
  memset(&table, 0, sizeof table);
  fill(DENSE);
  ft_job_frame hdr = frame_at(10, true);
  ft_job_frame stock = frame_at(10, false);
  qx_frame_estimate wanted = estimate(&hdr, 0);
  CHECK(wanted.is_seconds_known == false);
  CHECK(wanted.exposure.verdict == QX_HDR_NO_DMAX);
  CHECK(estimate(&stock, 0).is_seconds_known);
}

static void test_hdr_not_needed_keeps_the_stock_seconds(void) {
  measure_one_row();
  fill(CLEAR);
  ft_job_frame hdr = frame_at(10, true);
  ft_job_frame stock = frame_at(10, false);
  qx_frame_estimate wanted = estimate(&hdr, 0);
  CHECK(wanted.is_seconds_known);
  CHECK(wanted.exposure.verdict == QX_HDR_NOT_NEEDED);
  CHECK(wanted.seconds == estimate(&stock, 0).seconds);
}

static bool is_timed_on(const char* holder_id, double ppi, int bin) {
  qx_strip_view strip = {rows, LINES, PIXELS, &ONE_MM_A_PIXEL};
  ft_job_frame frame = frame_at(10, false);
  ft_crop_request request = window_of(&frame);
  request.ppi = ppi;
  request.bin_or_0_fastest = bin;
  return qx_estimate_frame(&strip, &table, &ft_lens_default, &frame, &request,
                           ft_find_holder(holder_id), 0)
    .is_seconds_known;
}

static void test_a_3x6x6_estimate_stops_at_its_3524_ceiling(void) {
  measure_one_row();
  fill(CLEAR);
  CHECK(is_timed_on("24x217", 2000, 2));
  CHECK(is_timed_on("3x6x6", 1762, 2));
  CHECK(is_timed_on("3x6x6", 2000, 2) == false);
}

int main(void) {
  load_repo_holders();
  test_a_dense_frame_takes_longer_with_hdr();
  test_focus_crops_add_their_seconds();
  test_a_solo_frame_is_timed_over_its_whole_window();
  test_a_shared_frame_is_timed_as_if_on_its_own();
  test_a_frame_off_the_preview_has_no_seconds();
  test_hdr_without_its_exposure_has_no_seconds();
  test_hdr_not_needed_keeps_the_stock_seconds();
  test_a_3x6x6_estimate_stops_at_its_3524_ceiling();
  return TEST_DONE();
}
