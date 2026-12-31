/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_scan_plan.h"
#include "ft_scan_time.h"
#include "qx_estimate.h"
#include "qx_exposure.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define MM_PER_INCH 25.4
#define WINDOW_PPI_NEVER_SLOWED 2000
#define WINDOW_PPI_SLOWED_THE_MOST 3460
#define DMAX_BIN 1
#define WINDOW_PIXELS 2000
#define TWO_FOCUS_CROPS 2
#define FRAME_6X6_WINDOW_PIXELS 7783
#define FRAME_6X6_WINDOW_LENGTH_MM 61
#define DMAX false
#define FAST true

static ft_job_frame frame_at(double along_mm, bool prefers_speed_over_dmax) {
  ft_job_frame frame;
  memset(&frame, 0, sizeof frame);
  frame.along_start_mm = along_mm;
  frame.across_start_mm = 10;
  frame.along_length_mm = 20;
  frame.across_width_mm = 20;
  frame.prefers_speed_over_dmax = prefers_speed_over_dmax;
  return frame;
}

static ft_crop_request window_of(const ft_job_frame* frame, double ppi) {
  ft_crop_request request;
  memset(&request, 0, sizeof request);
  request.ppi = ppi;
  request.bin_or_0_fastest = DMAX_BIN;
  request.w_mm = WINDOW_PIXELS * MM_PER_INCH / ppi;
  request.y_mm = frame->along_start_mm - FT_SCAN_CREEP_MARGIN_ALONG_MM;
  request.h_mm = frame->along_length_mm + 2 * FT_SCAN_CREEP_MARGIN_ALONG_MM;
  return request;
}

static double get_estimate(const ft_job_frame* frame,
                           const ft_crop_request* window,
                           uint32_t focus_crop_count) {
  double seconds = -1;
  ft_err error = {""};
  CHECK(qx_estimate_frame_seconds(
          frame, window, NULL, focus_crop_count,
          qx_get_window_exposure_x100(window, frame->prefers_speed_over_dmax),
          &seconds, &error) == 0);
  return seconds;
}

static double get_window_seconds(const ft_crop_request* window,
                                 uint32_t exposure_x100) {
  ft_frame_time_inputs inputs = {
    window->ppi,   (uint32_t)window->bin_or_0_fastest,
    window->h_mm,  qx_get_window_pixels_per_line(window),
    exposure_x100, 0,
    NULL};
  double seconds = -1;
  ft_err error = {""};
  CHECK(ft_estimate_frame_seconds(&inputs, &seconds, &error) == 0);
  return seconds;
}

static void test_a_solo_frame_is_timed_over_its_whole_window(void) {
  ft_job_frame frame = frame_at(10, DMAX);
  ft_crop_request window = window_of(&frame, WINDOW_PPI_NEVER_SLOWED);
  CHECK_NEAR(get_estimate(&frame, &window, 0),
             get_window_seconds(&window, FT_EXPOSURE_STOCK_X100), 1e-9);
}

static void test_a_dmax_frame_is_timed_at_the_exposure_of_its_window(void) {
  ft_job_frame dmax = frame_at(10, DMAX);
  ft_job_frame fast = frame_at(10, FAST);
  ft_crop_request window = window_of(&dmax, WINDOW_PPI_SLOWED_THE_MOST);
  uint32_t exposure = qx_get_window_exposure_x100(&window, DMAX);
  CHECK(exposure > FT_EXPOSURE_STOCK_X100);
  CHECK_NEAR(get_estimate(&dmax, &window, 0),
             get_window_seconds(&window, exposure), 1e-9);
  CHECK_NEAR(get_estimate(&fast, &window, 0),
             get_window_seconds(&window, FT_EXPOSURE_STOCK_X100), 1e-9);
}

static void test_a_shared_frame_is_timed_as_if_on_its_own(void) {
  ft_job_frame frame = frame_at(30, DMAX);
  ft_crop_request solo = window_of(&frame, WINDOW_PPI_SLOWED_THE_MOST);
  ft_crop_request shared = solo;
  shared.y_mm -= frame.along_length_mm;
  shared.h_mm += 2 * frame.along_length_mm;
  CHECK_NEAR(get_estimate(&frame, &shared, 0), get_estimate(&frame, &solo, 0),
             1e-9);
}

static void test_focus_crops_add_their_seconds(void) {
  ft_job_frame frame = frame_at(10, DMAX);
  ft_crop_request window = window_of(&frame, WINDOW_PPI_NEVER_SLOWED);
  CHECK_NEAR(get_estimate(&frame, &window, TWO_FOCUS_CROPS) -
               get_estimate(&frame, &window, 0),
             TWO_FOCUS_CROPS * FT_SCAN_FOCUS_CROP_SECONDS, 1e-9);
}

static void test_a_6x6_frame_at_3460_takes_about_23_minutes(void) {
  ft_job_frame frame = frame_at(10, DMAX);
  frame.along_length_mm =
    FRAME_6X6_WINDOW_LENGTH_MM - 2 * FT_SCAN_CREEP_MARGIN_ALONG_MM;
  ft_crop_request window = window_of(&frame, WINDOW_PPI_SLOWED_THE_MOST);
  window.w_mm =
    FRAME_6X6_WINDOW_PIXELS * MM_PER_INCH / WINDOW_PPI_SLOWED_THE_MOST;
  CHECK(qx_get_window_pixels_per_line(&window) == FRAME_6X6_WINDOW_PIXELS);
  CHECK_NEAR(get_estimate(&frame, &window, 0) / 60, 23, 1);
  frame.prefers_speed_over_dmax = FAST;
  CHECK_NEAR(get_estimate(&frame, &window, 0) / 60, 14, 1);
}

static bool is_timed_on(const char* holder_id, double ppi, int bin) {
  ft_job_frame frame = frame_at(10, DMAX);
  ft_crop_request window = window_of(&frame, ppi);
  window.bin_or_0_fastest = bin;
  double seconds;
  ft_err error;
  return qx_estimate_frame_seconds(
           &frame, &window, ft_find_holder(holder_id), 0,
           qx_get_window_exposure_x100(&window, DMAX), &seconds, &error) == 0;
}

static void test_a_3x6x6_estimate_stops_at_its_3524_ceiling(void) {
  CHECK(is_timed_on("24x217", 2000, 2));
  CHECK(is_timed_on("3x6x6", 1762, 2));
  CHECK(is_timed_on("3x6x6", 2000, 2) == false);
}

int main(void) {
  load_repo_holders();
  test_a_solo_frame_is_timed_over_its_whole_window();
  test_a_dmax_frame_is_timed_at_the_exposure_of_its_window();
  test_a_shared_frame_is_timed_as_if_on_its_own();
  test_focus_crops_add_their_seconds();
  test_a_3x6x6_estimate_stops_at_its_3524_ceiling();
  test_a_6x6_frame_at_3460_takes_about_23_minutes();
  return TEST_DONE();
}
