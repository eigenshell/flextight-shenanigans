/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus_text.h"
#include "ft_geom.h"
#include "ft_preview.h"
#include "qx_focus_sweep.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define PIXELS FT_PREVIEW_PIXEL_COUNT
#define LINE_VALUES (PIXELS * 3)
#define CALIBRATION_DARK_LINES 12
#define CALIBRATION_WHITE_LINES 12
#define CALIBRATION_LINES (CALIBRATION_DARK_LINES + CALIBRATION_WHITE_LINES)
#define DARK_LEVEL 1000
#define WHITE_LEVEL 13000
#define LINES_IN_36_MM 378
#define LINES_OF_BARE_BASE 40
#define PIXELS_PER_STRIPE 40
#define REPLY_BYTES 2048

static uint16_t calibration[CALIBRATION_LINES * LINE_VALUES];
static uint16_t line[LINE_VALUES];
static char reply_text[REPLY_BYTES];

static int32_t begin_preview(qx_focus_sweep* focus, const char* holder_id,
                             ft_err* error) {
  char meta[128];
  for(size_t i = 0; i < sizeof calibration / sizeof calibration[0]; i++)
    calibration[i] =
      i / LINE_VALUES < CALIBRATION_DARK_LINES ? DARK_LEVEL : WHITE_LEVEL;
  snprintf(meta, sizeof meta, "px=%d\nppi=266.6667\nx=%d\nbin=12\nholder=%s\n",
           PIXELS, FT_PREVIEW_FIRST_PIXEL, holder_id);
  return qx_focus_sweep_begin_preview(
    focus, FT_DEFAULT_CCD_CENTRE_PIXEL, calibration, sizeof calibration, NULL,
    0, meta, strlen(meta), FT_FILM_NEGATIVE, error);
}

static void feed(qx_focus_sweep* focus, int32_t line_count, bool is_image) {
  ft_err error = {""};
  for(int32_t l = 0; l < line_count; l++) {
    for(size_t i = 0; i < LINE_VALUES; i++) {
      bool is_dense =
        is_image && (i / 3 / PIXELS_PER_STRIPE + (size_t)l / 40) % 2 == 0;
      int32_t divisor = is_dense ? 40 : is_image ? 10 : 2;
      line[i] = (uint16_t)(DARK_LEVEL + (WHITE_LEVEL - DARK_LEVEL) / divisor);
    }
    CHECK(qx_focus_sweep_feed_preview(focus, line, sizeof line, &error) == 0);
  }
}

static double get_first_preview_column_across_mm(void) {
  ft_preview preview = *ft_find_preview("standard");
  ft_axes axes;
  preview.ppi_along_and_across = 266.6667;
  ft_get_preview_axes(&preview, ft_find_holder("24x217"),
                      FT_PREVIEW_FIRST_PIXEL, FT_DEFAULT_CCD_CENTRE_PIXEL,
                      &axes);
  return axes.pixel_0_centre_across_mm;
}

static qx_focus_sweep* begin_on_a_picture(void) {
  qx_focus_sweep* focus = calloc(1, sizeof *focus);
  ft_err error = {""};
  CHECK(begin_preview(focus, "24x217", &error) == 0);
  CHECK_NEAR(focus->preview.axes.pixel_0_centre_across_mm,
             get_first_preview_column_across_mm(), 1e-9);
  feed(focus, LINES_OF_BARE_BASE, false);
  feed(focus, LINES_IN_36_MM, true);
  feed(focus, LINES_OF_BARE_BASE, false);
  CHECK(qx_focus_sweep_end_preview(focus, &error) == 0);
  CHECK(qx_focus_sweep_begin(focus, "", 0, "", &error) == 0);
  return focus;
}

static int32_t ask_next(qx_focus_sweep* focus, ft_err* error) {
  qx_out reply = {0};
  int32_t status = qx_focus_sweep_next(focus, &reply, error);
  CHECK(reply.length < sizeof reply_text);
  if(reply.length > 0) memcpy(reply_text, reply.bytes, reply.length);
  reply_text[reply.length] = 0;
  qx_out_free(&reply);
  return status;
}

static double number_after(const char* text, const char* key) {
  const char* found = strstr(text, key);
  CHECK(found != NULL);
  return found == NULL ? NAN : strtod(found + strlen(key), NULL);
}

static int add_the_crops_asked_for(qx_focus_sweep* focus, double peak_steps,
                                   double contrast) {
  const char* at = strstr(reply_text, "\"offsets\":[");
  int count = 0;
  if(at == NULL) return 0;
  at += strlen("\"offsets\":[");
  while(*at != ']') {
    char* end;
    ft_err error = {""};
    double offset = strtod(at, &end);
    double x = (offset - peak_steps) / 3000;
    CHECK(qx_focus_sweep_add_crop(focus, offset, 0.01 + contrast * exp(-x * x),
                                  &error) == 0);
    count++;
    at = *end == ',' ? end + 1 : end;
  }
  return count;
}

static void test_three_scales_end_in_a_corrected_focus_txt(void) {
  static const double peaks[] = {600, -400, 250};
  qx_focus_sweep* focus = begin_on_a_picture();
  ft_err error = {""};
  int crops_at_scale[FT_FOCUS_SWEEP_SCALE_COUNT] = {0};
  for(;;) {
    CHECK(ask_next(focus, &error) == 0);
    if(strstr(reply_text, "focus_txt") != NULL || reply_text[0] == 0) break;
    int scale = (int)number_after(reply_text, "\"scale\":");
    CHECK_NEAR(number_after(reply_text, "\"ppi\":"),
               FT_FOCUS_SWEEP_SCALES_ASCENDING_PPI[scale], 1e-9);
    CHECK(number_after(reply_text, "\"bin\":") == 1);
    int added = add_the_crops_asked_for(focus, peaks[scale], 0.2);
    CHECK(added > 0);
    if(added == 0) break;
    crops_at_scale[scale] += added;
  }
  for(int i = 0; i < FT_FOCUS_SWEEP_SCALE_COUNT; i++) {
    CHECK(crops_at_scale[i] >= FT_FOCUS_SWEEP_FIRST_CROPS);
    CHECK_NEAR(focus->peaks_steps[i], peaks[i], 60);
  }
  CHECK(strstr(reply_text, "film = ") != NULL);
  qx_focus_sweep_free(focus);
  free(focus);
}

static void test_the_crop_lies_in_the_window_and_on_the_frame(void) {
  qx_focus_sweep* focus = begin_on_a_picture();
  ft_err error = {""};
  CHECK(ask_next(focus, &error) == 0);
  const char* window = strstr(reply_text, "\"window\":");
  const char* crop = strstr(reply_text, "\"crop\":");
  CHECK(window != NULL && crop != NULL);
  double window_x = number_after(window, "\"x\":");
  double window_w = number_after(window, "\"w\":");
  double crop_x = number_after(crop, "\"x\":");
  double crop_w = number_after(crop, "\"w\":");
  double crop_y = number_after(crop, "\"y\":");
  CHECK(crop_x >= window_x && crop_x + crop_w <= window_x + window_w);
  CHECK(crop_w >= 2000);
  CHECK(strstr(reply_text, "\"holder\":\"24x217\"") != NULL);
  CHECK(crop_y > 3000 && crop_y < 41000);
  CHECK(number_after(window, "\"y\":") == crop_y);
  qx_focus_sweep_free(focus);
  free(focus);
}

static void test_crops_without_detail_end_in_a_reason(void) {
  qx_focus_sweep* focus = begin_on_a_picture();
  ft_err error = {""};
  int32_t status = 0;
  for(int i = 0; i < 20 && status == 0; i++) {
    status = ask_next(focus, &error);
    if(status == 0) add_the_crops_asked_for(focus, 0, 0);
  }
  CHECK(status == -1);
  CHECK(strstr(error.message, "no grain or detail") != NULL);
  qx_focus_sweep_free(focus);
  free(focus);
}

static void test_a_preview_without_a_frame_is_refused(void) {
  qx_focus_sweep* focus = calloc(1, sizeof *focus);
  ft_err error = {""};
  CHECK(qx_focus_sweep_begin(focus, "", 0, "", &error) == 0);
  CHECK(begin_preview(focus, "24x217", &error) == 0);
  feed(focus, LINES_OF_BARE_BASE, false);
  CHECK(qx_focus_sweep_end_preview(focus, &error) == -1);
  CHECK(strcmp(error.message, "no frame with a picture was found") == 0);
  CHECK(ask_next(focus, &error) == -1);
  qx_focus_sweep_free(focus);
  free(focus);
}

static void test_a_holder_that_cannot_do_every_scale_is_refused(void) {
  qx_focus_sweep* focus = calloc(1, sizeof *focus);
  ft_err error = {""};
  CHECK(qx_focus_sweep_begin(focus, "", 0, "", &error) == 0);
  CHECK(begin_preview(focus, "3x6x6", &error) == -1);
  CHECK(strstr(error.message, "35 mm holder") != NULL);
  CHECK(begin_preview(focus, "no-such-holder", &error) == -1);
  qx_focus_sweep_free(focus);
  free(focus);
}

static void test_a_bad_focus_txt_is_refused(void) {
  qx_focus_sweep* focus = calloc(1, sizeof *focus);
  ft_err error = {""};
  CHECK(qx_focus_sweep_begin(focus, "nonsense", 8, "", &error) == -1);
  qx_focus_sweep_free(focus);
  free(focus);
}

static double film_steps_used(const char* connected_scanner_id_or_empty) {
  static const char TEXT[] =
    "# scanner FP00804010\nfilm = 1470000\nw = 268105\nfl = 317836\n"
    "p = 0.00034799\n";
  qx_focus_sweep* focus = calloc(1, sizeof *focus);
  ft_err error = {""};
  CHECK(qx_focus_sweep_begin(focus, TEXT, strlen(TEXT),
                             connected_scanner_id_or_empty, &error) == 0);
  double film_steps = focus->lens.film_steps;
  qx_focus_sweep_free(focus);
  free(focus);
  return film_steps;
}

static void test_another_scanners_curve_is_not_built_on(void) {
  CHECK(film_steps_used("FP00804010") == 1470000);
  CHECK(film_steps_used("") == 1470000);
  CHECK(film_steps_used("FP00804011") == ft_lens_default.film_steps);
}

int main(void) {
  load_repo_holders();
  test_three_scales_end_in_a_corrected_focus_txt();
  test_the_crop_lies_in_the_window_and_on_the_frame();
  test_crops_without_detail_end_in_a_reason();
  test_a_preview_without_a_frame_is_refused();
  test_a_holder_that_cannot_do_every_scale_is_refused();
  test_a_bad_focus_txt_is_refused();
  test_another_scanners_curve_is_not_built_on();
  return TEST_DONE();
}
