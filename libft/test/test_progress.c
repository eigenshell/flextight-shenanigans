/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_progress.h"
#include "test/ftest.h"

static void check_formats_as(const ft_progress* p, const char* want) {
  char buf[400];
  size_t n = ft_format_progress(p, buf, sizeof buf);
  CHECK(n == strlen(want) && strcmp(buf, want) == 0);
}

static void check_is_bad(const ft_progress* p) {
  char buf[400];
  CHECK(ft_format_progress(p, buf, sizeof buf) == FT_PROGRESS_BAD);
}

static void test_wire_format_begin_per_kind(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_BEGIN;
  p.kind = FT_PROGRESS_WINDOW;
  p.number = 3;
  check_formats_as(&p, "progress begin window 3\n");
  p.kind = FT_PROGRESS_PREVIEW;
  p.number = 1;
  check_formats_as(&p, "progress begin preview 1\n");
  p.kind = FT_PROGRESS_FRAME;
  p.number = 12;
  check_formats_as(&p, "progress begin frame 12\n");
  p.kind = FT_PROGRESS_PASS;
  p.number = 2;
  check_formats_as(&p, "progress begin pass 2\n");
}

static void test_wire_format_begin_upload_for_microcode_before_a_run(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_BEGIN;
  p.kind = FT_PROGRESS_UPLOAD;
  p.number = 1;
  check_formats_as(&p, "progress begin upload 1\n");
  p.kind = (ft_progress_kind)(FT_PROGRESS_UPLOAD + 1);
  check_is_bad(&p);
}

static void test_wire_format_unit_lines_and_calibration(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_UNIT;
  p.kind = FT_PROGRESS_WINDOW;
  p.number = 2;
  p.label = 5;
  check_formats_as(&p, "progress unit window 2 5\n");
  p.type = FT_PROGRESS_LINES;
  p.step = 812;
  p.total = 1890;
  check_formats_as(&p, "progress lines 812/1890\n");
  p.type = FT_PROGRESS_CALIBRATION;
  p.step = 50;
  p.total = 200;
  check_formats_as(&p, "progress calibration 50/200\n");
}

static void test_calibration_past_the_flood_is_bad(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_CALIBRATION;
  p.step = 201;
  p.total = 200;
  check_is_bad(&p);
}

static void test_wire_format_file_and_end(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FILE;
  strcpy(p.path, "C:\\scans\\my strip\\strip_win05.raw");
  check_formats_as(&p, "progress file C:\\scans\\my strip\\strip_win05.raw\n");
  p.type = FT_PROGRESS_END;
  p.status = FT_PROGRESS_OK;
  check_formats_as(&p, "progress end ok\n");
  p.status = FT_PROGRESS_STOPPED;
  check_formats_as(&p, "progress end stopped\n");
  p.status = FT_PROGRESS_FAILED;
  check_formats_as(&p, "progress end failed\n");
  p.status = FT_PROGRESS_REFUSED;
  check_formats_as(&p, "progress end refused\n");
}

static void test_wire_format_focus_crop_with_and_without_frame(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FOCUS;
  p.step = 3;
  p.label = 0;
  check_formats_as(&p, "progress focus 3\n");
  p.label = 2;
  p.focus_offset_steps = 500;
  check_formats_as(&p, "progress focus 3 frame 2 at +500\n");
  p.focus_offset_steps = -1250;
  check_formats_as(&p, "progress focus 3 frame 2 at -1250\n");
  p.focus_offset_steps = 0;
  check_formats_as(&p, "progress focus 3 frame 2 at +0\n");
}

static void test_focus_crops_count_from_1(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FOCUS;
  p.step = 0;
  p.label = 2;
  check_is_bad(&p);
}

static void test_wire_format_sharp_with_4_decimals(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_SHARP;
  p.focus_offset_steps = -500;
  p.sharpness = 0.0412;
  check_formats_as(&p, "progress sharp -500 0.0412\n");
  p.focus_offset_steps = 750;
  p.sharpness = 1.5;
  check_formats_as(&p, "progress sharp +750 1.5000\n");
}

static void test_negative_sharpness_is_bad(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_SHARP;
  p.sharpness = -1;
  check_is_bad(&p);
}

static void test_wire_format_focused_per_source(void) {
  ft_progress p;
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FOCUSED;
  p.focus_offset_steps = 620;
  p.focus_source = FT_PROGRESS_FOCUS_MEASURED_BY_BRACKET;
  check_formats_as(&p, "progress focused +620 measured\n");
  p.focus_source = FT_PROGRESS_FOCUS_CHECKED_AT_HIGHER_MAGNIFICATION;
  check_formats_as(&p, "progress focused +620 checked\n");
  p.focus_offset_steps = -300;
  p.focus_source = FT_PROGRESS_FOCUS_CARRIED_FROM_EARLIER_UNIT;
  check_formats_as(&p, "progress focused -300 carried\n");
  p.focus_offset_steps = 0;
  p.focus_source = FT_PROGRESS_FOCUS_NO_PEAK;
  check_formats_as(&p, "progress focused +0 none\n");
}

static void test_path_with_line_break_or_empty_is_bad_and_writes_nothing(void) {
  ft_progress p;
  char buf[400];
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FILE;
  strcpy(p.path, "a\nb");
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD &&
        buf[0] == 0);
  p.path[0] = 0;
  check_is_bad(&p);
}

static void test_cut_short_line_returns_needed_length_nul_terminated(void) {
  ft_progress p;
  char buf[400];
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_END;
  p.status = FT_PROGRESS_OK;
  CHECK(ft_format_progress(&p, buf, 5) == 16 && strcmp(buf, "prog") == 0);
}

int main(void) {
  test_wire_format_begin_per_kind();
  test_wire_format_begin_upload_for_microcode_before_a_run();
  test_wire_format_unit_lines_and_calibration();
  test_calibration_past_the_flood_is_bad();
  test_wire_format_file_and_end();
  test_wire_format_focus_crop_with_and_without_frame();
  test_focus_crops_count_from_1();
  test_wire_format_sharp_with_4_decimals();
  test_negative_sharpness_is_bad();
  test_wire_format_focused_per_source();
  test_path_with_line_break_or_empty_is_bad_and_writes_nothing();
  test_cut_short_line_returns_needed_length_nul_terminated();
  return TEST_DONE();
}
