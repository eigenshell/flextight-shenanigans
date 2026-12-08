/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <string.h>

#include "ft_exposure.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "qx_exposure.h"
#include "test/ftest.h"

#define PIXELS 40
#define LINES 40
#define DENSE 0.0005f
#define CLEAR 0.5f
#define WIDE_WINDOW_PIXELS 2000
#define NARROW_WINDOW_PIXELS 100
#define DMAX_BIN 1
#define FAST_BIN 3
#define WINDOW_PPI_THE_DRUM_SLOWS_FREELY 2000
#define WINDOW_PPI_THE_DRUM_SLOWS_PART_WAY 4000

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
  row->optical_scale_ppi = 6000;
  for(int channel = 0; channel < 3; channel++) {
    row->mean_dark_dn[channel] = 330;
    row->mean_white_minus_dark_dn[channel] = 4000;
    row->read_noise_sigma_dn[channel] = 3;
    row->dmax[channel] = 3;
  }
  table.count = 1;
}

static ft_job_frame frame_at(double along_mm, double across_mm) {
  ft_job_frame frame;
  memset(&frame, 0, sizeof frame);
  frame.along_start_mm = along_mm;
  frame.across_start_mm = across_mm;
  frame.along_length_mm = 20;
  frame.across_width_mm = 20;
  return frame;
}

static ft_line_period_setting dmax(uint32_t pixels_per_line) {
  ft_line_period_setting setting = {DMAX_BIN, pixels_per_line};
  return setting;
}

static qx_frame_exposure advise_at(const ft_job_frame* frame,
                                   uint32_t window_ppi,
                                   ft_line_period_setting setting) {
  qx_strip_view strip = {rows, LINES, PIXELS, &ONE_MM_A_PIXEL};
  qx_frame_exposure advice;
  qx_advise_frame_exposure(&strip, &table, &ft_lens_default, frame, 6000,
                           window_ppi, setting, &advice);
  return advice;
}

static qx_frame_exposure advise(const ft_job_frame* frame,
                                ft_line_period_setting setting) {
  return advise_at(frame, WINDOW_PPI_THE_DRUM_SLOWS_FREELY, setting);
}

static bool does_sancho_place_the_drum(uint32_t window_ppi,
                                       uint32_t exposure_x100,
                                       ft_line_period_setting setting) {
  uint8_t byte = FT_LINE_PERIOD_BYTE_STOCK;
  if(ft_find_line_period_byte_for_exposure(exposure_x100, setting, &byte) != 0)
    return false;
  uint32_t stretch = ft_get_line_period_stretch_x10000(byte, setting);
  return ft_is_drum_resolution_field_within_reach(ft_get_stretched_drum_field(
    window_ppi * FT_RESOLUTION_FIELD_PER_PPI, stretch));
}

static void expect_refused(qx_frame_exposure advice, qx_hdr_verdict verdict) {
  CHECK(advice.verdict == verdict);
  CHECK(advice.exposure_x100 == FT_EXPOSURE_STOCK_X100);
}

static bool says(qx_hdr_verdict verdict, const char* why) {
  return strcmp(qx_say_why_hdr_is_not_usable_or_null(verdict), why) == 0;
}

static void test_each_verdict_says_its_reason(void) {
  CHECK(qx_say_why_hdr_is_not_usable_or_null(QX_HDR_USABLE) == NULL);
  CHECK(says(QX_HDR_NOT_NEEDED, "not needed, dmax above noise floor"));
  CHECK(says(QX_HDR_NO_DMAX, "no dmax measured at this scale"));
  CHECK(says(QX_HDR_NO_PREVIEW, "no preview for this frame"));
  CHECK(says(QX_HDR_LINE_TIME_NOT_MEASURED,
             "line time not measured at this bin and width"));
  CHECK(says(QX_HDR_DRUM_CANNOT_SLOW, "drum can't slow enough at this ppi"));
}

static void test_a_dense_frame_gets_the_advised_exposure(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame frame = frame_at(10, 10);
  qx_frame_exposure advice = advise(&frame, dmax(WIDE_WINDOW_PIXELS));
  CHECK(advice.verdict == QX_HDR_USABLE);
  CHECK(advice.exposure_x100 > FT_EXPOSURE_STOCK_X100 &&
        advice.exposure_x100 <= FT_EXPOSURE_MAX_MEASURED_LINEAR_X100);
}

static void test_a_thin_frame_does_not_need_hdr(void) {
  measure_one_row();
  fill(CLEAR);
  ft_job_frame frame = frame_at(10, 10);
  expect_refused(advise(&frame, dmax(WIDE_WINDOW_PIXELS)), QX_HDR_NOT_NEEDED);
}

static void test_a_frame_off_the_preview_has_no_advice(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame frame = frame_at(LINES + 5, 10);
  expect_refused(advise(&frame, dmax(WIDE_WINDOW_PIXELS)), QX_HDR_NO_PREVIEW);
  qx_frame_exposure advice;
  frame = frame_at(10, 10);
  qx_advise_frame_exposure(NULL, &table, &ft_lens_default, &frame, 6000,
                           WINDOW_PPI_THE_DRUM_SLOWS_FREELY,
                           dmax(WIDE_WINDOW_PIXELS), &advice);
  expect_refused(advice, QX_HDR_NO_PREVIEW);
}

static void test_no_dmax_measured_means_no_hdr(void) {
  memset(&table, 0, sizeof table);
  fill(DENSE);
  ft_job_frame frame = frame_at(10, 10);
  expect_refused(advise(&frame, dmax(WIDE_WINDOW_PIXELS)), QX_HDR_NO_DMAX);
}

static void test_a_setting_never_measured_gets_no_hdr(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame frame = frame_at(10, 10);
  expect_refused(advise(&frame, dmax(NARROW_WINDOW_PIXELS)),
                 QX_HDR_LINE_TIME_NOT_MEASURED);
  ft_line_period_setting fast = {FAST_BIN, WIDE_WINDOW_PIXELS};
  expect_refused(advise(&frame, fast), QX_HDR_LINE_TIME_NOT_MEASURED);
}

static void test_the_exposure_is_capped_to_the_drums_reach(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame frame = frame_at(10, 10);
  qx_frame_exposure free = advise(&frame, dmax(WIDE_WINDOW_PIXELS));
  qx_frame_exposure capped = advise_at(
    &frame, WINDOW_PPI_THE_DRUM_SLOWS_PART_WAY, dmax(WIDE_WINDOW_PIXELS));
  uint32_t reach = ft_find_exposure_reach_x100(
    WINDOW_PPI_THE_DRUM_SLOWS_PART_WAY, dmax(WIDE_WINDOW_PIXELS));
  CHECK(capped.verdict == QX_HDR_USABLE);
  CHECK(capped.exposure_x100 < free.exposure_x100);
  CHECK(capped.exposure_x100 <= reach);
  CHECK(capped.exposure_x100 >= FT_EXPOSURE_LEAST_WORTH_THE_TIME_X100);
  CHECK(does_sancho_place_the_drum(WINDOW_PPI_THE_DRUM_SLOWS_PART_WAY,
                                   capped.exposure_x100,
                                   dmax(WIDE_WINDOW_PIXELS)));
  CHECK(does_sancho_place_the_drum(WINDOW_PPI_THE_DRUM_SLOWS_PART_WAY,
                                   free.exposure_x100,
                                   dmax(WIDE_WINDOW_PIXELS)) == false);
}

static void test_at_the_firmware_ppi_the_drum_cannot_slow(void) {
  measure_one_row();
  fill(DENSE);
  ft_job_frame frame = frame_at(10, 10);
  expect_refused(
    advise_at(&frame, FT_FIRMWARE_PPI_MAX, dmax(WIDE_WINDOW_PIXELS)),
    QX_HDR_DRUM_CANNOT_SLOW);
}

int main(void) {
  test_each_verdict_says_its_reason();
  test_a_dense_frame_gets_the_advised_exposure();
  test_a_thin_frame_does_not_need_hdr();
  test_a_frame_off_the_preview_has_no_advice();
  test_no_dmax_measured_means_no_hdr();
  test_a_setting_never_measured_gets_no_hdr();
  test_the_exposure_is_capped_to_the_drums_reach();
  test_at_the_firmware_ppi_the_drum_cannot_slow();
  return TEST_DONE();
}
