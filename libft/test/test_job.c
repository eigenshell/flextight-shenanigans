/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_focus_io.h"
#include "ft_job.h"
#include "ft_stream_io.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

static int32_t write_job(const ft_job* job, FILE* f) {
  size_t length = ft_format_job(job, NULL, 0);
  if(length == FT_JOB_FIELD_OUT_OF_RANGE) return -1;
  char* t = malloc(length + 1);
  CHECK(t != NULL);
  ft_format_job(job, t, length + 1);
  int32_t rc = fwrite(t, 1, length, f) == length ? 0 : -1;
  free(t);
  return rc;
}

static int32_t read_job(ft_job* job, FILE* f, ft_err* e) {
  size_t length;
  char* t = ft_read_whole_stream(f, &length);
  CHECK(t != NULL);
  int32_t rc = ft_parse_job(job, t, length, e);
  free(t);
  return rc;
}

static FILE* text(const char* s) {
  FILE* f = tmpfile();
  fputs(s, f);
  rewind(f);
  return f;
}

static int32_t read_text(ft_job* job, const char* s, ft_err* e) {
  FILE* f = text(s);
  int32_t rc = read_job(job, f, e);
  fclose(f);
  return rc;
}

static size_t write_to_buffer(const ft_job* job, char* buffer, size_t size) {
  FILE* f = tmpfile();
  CHECK(write_job(job, f) == 0);
  rewind(f);
  size_t n = fread(buffer, 1, size - 1, f);
  buffer[n] = 0;
  fclose(f);
  return n;
}

static ft_job g_job, g_back;

static void make_two_frame_job(ft_job* a) {
  memset(a, 0, sizeof *a);
  strcpy(a->holder_type, "24x217");
  a->film = FT_FILM_SLIDE;
  a->focus_mode = FT_FOCUS_PER_FRAME;
  a->shifted_focus_offset_steps = 2400;
  a->frame_count = 2;
  a->frames[0].number = 1;
  a->frames[0].type = FT_FRAME_FULL;
  a->frames[0].is_included = 1;
  a->frames[0].output_ppi = 3150;
  a->frames[0].along_start_mm = 4.1;
  a->frames[0].across_start_mm = 1.6;
  a->frames[0].along_length_mm = 36.2;
  a->frames[0].across_width_mm = 24.4;
  a->frames[0].tilt_degrees = 0.12;
  a->frames[1].number = 2;
  a->frames[1].type = FT_FRAME_PARTIAL;
  a->frames[1].is_included = 0;
  a->frames[1].output_ppi = 2000;
  a->frames[1].along_start_mm = 42;
  a->frames[1].across_start_mm = 4.1;
  a->frames[1].along_length_mm = 20;
  a->frames[1].across_width_mm = 24;
  a->frames[1].has_sprockets_in_window = 1;
  a->frames[1].should_straighten = 1;
  a->frames[1].is_detection_unsure = 1;
  a->frames[1].measured_focus_offset_steps = -800;
  a->frames[1].was_scanned = 1;
}

static void test_job_round_trips_through_a_stream(void) {
  ft_job* a = &g_job;
  ft_job* b = &g_back;
  ft_err e;
  make_two_frame_job(a);
  FILE* f = tmpfile();
  CHECK(write_job(a, f) == 0);
  rewind(f);
  CHECK(read_job(b, f, &e) == 0);
  fclose(f);
  CHECK(strcmp(b->holder_type, "24x217") == 0);
  CHECK(b->film == FT_FILM_SLIDE && b->focus_mode == FT_FOCUS_PER_FRAME);
  CHECK(b->shifted_focus_offset_steps == 2400 && b->frame_count == 2);
  CHECK(b->frames[0].number == 1 &&
        b->frames[0].type == FT_FRAME_FULL &&
        b->frames[0].is_included);
  CHECK_NEAR(b->frames[0].output_ppi, 3150, 1e-9);
  CHECK_NEAR(b->frames[0].along_length_mm, 36.2, 0.006);
  CHECK_NEAR(b->frames[0].tilt_degrees, 0.12, 0.006);
  CHECK(b->frames[1].type == FT_FRAME_PARTIAL && !b->frames[1].is_included);
  CHECK(b->frames[1].has_sprockets_in_window &&
        b->frames[1].should_straighten &&
        b->frames[1].is_detection_unsure);
  CHECK(b->frames[1].measured_focus_offset_steps == -800 &&
        b->frames[1].was_scanned);
  CHECK(b->frames[0].source_line_or_0 > 0 &&
        b->frames[1].source_line_or_0 > b->frames[0].source_line_or_0);
}

static void test_bin_0_scans_with_the_fastest_bin(void) {
  ft_err e;
  make_two_frame_job(&g_job);
  char buffer[8192];
  size_t n = ft_format_job(&g_job, buffer, sizeof buffer);
  CHECK(ft_parse_job(&g_back, buffer, n, &e) == 0);
  CHECK(g_back.frames[0].bin_or_0_fastest == 0 &&
        ft_get_frame_bin(&g_back.frames[0], FT_SCALE_MAX_PPI) == 2);
}

static void test_user_type_is_written_and_read_back_as_user(void) {
  ft_job* a = &g_job;
  ft_job* b = &g_back;
  ft_err e;
  make_two_frame_job(a);
  a->frames[0].type = FT_FRAME_USER_EDITED;
  FILE* f = tmpfile();
  CHECK(write_job(a, f) == 0);
  rewind(f);
  CHECK(read_job(b, f, &e) == 0);
  fclose(f);
  CHECK(b->frames[0].type == FT_FRAME_USER_EDITED);
  char text[8192];
  size_t n = ft_format_job(a, text, sizeof text);
  CHECK(n < sizeof text && strstr(text, "type = user\n") != NULL);
  CHECK(ft_parse_job(b, text, n, &e) == 0);
  CHECK(b->frames[0].type == FT_FRAME_USER_EDITED);
}

static void test_next_frame_is_written_only_above_highest_plus_one(void) {
  ft_err e;
  char text[8192];
  make_two_frame_job(&g_job);
  g_job.next_frame_number = 9;
  size_t n = ft_format_job(&g_job, text, sizeof text);
  CHECK(n < sizeof text && strstr(text, "next_frame = 9\n") != NULL);
  CHECK(ft_parse_job(&g_back, text, n, &e) == 0);
  CHECK(g_back.next_frame_number == 9);
  g_job.next_frame_number = 0;
  n = ft_format_job(&g_job, text, sizeof text);
  CHECK(strstr(text, "next_frame") == NULL);
  CHECK(ft_parse_job(&g_back, text, n, &e) == 0);
  CHECK(g_back.next_frame_number == 3);
}

static void test_next_frame_in_use_takes_the_one_past_the_highest(void) {
  ft_err e;
  char text[] =
    "[strip]\nholder = 24x217\nnext_frame = 1\n"
    "\n[frame 4]\ntype = full\ninclude = yes\nppi = 2000\n"
    "window = 4.000 1.600 36.000 24.400\n";
  CHECK(ft_parse_job(&g_back, text, strlen(text), &e) == 0);
  CHECK(g_back.next_frame_number == 5);
}

static void test_next_frame_of_a_strip_without_frames_is_1(void) {
  ft_err e;
  const char* text = "[strip]\nholder = 24x217\n";
  CHECK(ft_parse_job(&g_back, text, strlen(text), &e) == 0);
  CHECK(g_back.next_frame_number == 1);
}

static void test_bin_is_written_read_back_and_its_options_listed(void) {
  ft_err e;
  char buf[4096];
  make_two_frame_job(&g_job);
  g_job.frames[1].bin_or_0_fastest = 1;
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(strstr(buf, "bin = 0") != NULL && strstr(buf, "bin = 1") != NULL);
  CHECK(strstr(buf, "# bin options at 3150 ppi") != NULL);
  CHECK(strstr(buf,
               "# bin options at 2000 ppi (time, light): "
               "3: ") != NULL);
  CHECK(read_text(&g_back, buf, &e) == 0);
  CHECK(g_back.frames[0].bin_or_0_fastest == 0 &&
        g_back.frames[1].bin_or_0_fastest == 1 &&
        ft_get_frame_bin(&g_back.frames[1], FT_SCALE_MAX_PPI) == 1);
}

static void test_film_base_round_trips_and_absent_means_not_set(void) {
  ft_err e;
  char buf[4096];
  make_two_frame_job(&g_job);
  g_job.has_film_base = 1;
  g_job.base_or_slide_black_density[0] = 0.2512;
  g_job.base_or_slide_black_density[1] = 0.6;
  g_job.base_or_slide_black_density[2] = 0.9177;
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(read_text(&g_back, buf, &e) == 0);
  CHECK(g_back.has_film_base);
  CHECK_NEAR(g_back.base_or_slide_black_density[0], 0.2512, 1e-9);
  CHECK_NEAR(g_back.base_or_slide_black_density[2], 0.9177, 1e-9);
  make_two_frame_job(&g_job);
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(read_text(&g_back, buf, &e) == 0);
  CHECK(!g_back.has_film_base);
}

static void test_film_base_is_three_densities_from_0_to_4_5(void) {
  ft_err e;
  CHECK(read_text(&g_back, "[strip]\nholder = 24x217\nfilm_base = 0.2 0.5\n",
                  &e) == -1);
  CHECK(read_text(&g_back, "[strip]\nholder = 24x217\nfilm_base = 0.2 0.5 5\n",
                  &e) == -1);
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\nfilm_base = 0.2 0.5 0.9 1\n",
                  &e) == -1);
  CHECK(
    read_text(&g_back,
              "[strip]\nholder = 24x217\nfilm_base = 0.2 0.5 0.9   # comment\n",
              &e) == 0 &&
    g_back.has_film_base);
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\nfilm_base = -0.1 0.5 0.9\n",
                  &e) == -1);
}

static void make_job_with_scans(ft_job* c) {
  memset(c, 0, sizeof *c);
  strcpy(c->holder_type, "24x217");
  c->target_long_side_pixels_or_0 = 2000;
  c->every_frame_at_strip_ppi = 1;
  c->frame_count = 3;
  for(size_t n = 0; n < 3; n++) {
    c->frames[n].number = (int)n + 1;
    c->frames[n].type = FT_FRAME_HALF;
    c->frames[n].is_included = n != 1;
    c->frames[n].output_ppi = 1500;
    c->frames[n].bin_or_0_fastest = 1;
    c->frames[n].along_start_mm = 3 + 19.0 * n;
    c->frames[n].across_start_mm = 4;
    c->frames[n].along_length_mm = 18;
    c->frames[n].across_width_mm = 24;
    c->frames[n].scan_or_0 = n == 0 ? 1 : n == 2 ? 2 : 0;
  }
}

static void read_back_job_with_scans(ft_job* b) {
  ft_err e;
  char buf[4096];
  make_job_with_scans(&g_job);
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(read_text(b, buf, &e) == 0);
}

static void test_target_and_scan_keys_round_trip(void) {
  ft_err e;
  char buf[4096];
  make_job_with_scans(&g_job);
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(strstr(buf, "\ntarget_px = 2000") &&
        strstr(buf, "\nevery_frame_at_strip_ppi = yes"));
  CHECK(strstr(buf, "\nscan = 2") != NULL);
  CHECK(read_text(&g_back, buf, &e) == 0);
  CHECK(g_back.target_long_side_pixels_or_0 == 2000 &&
        g_back.every_frame_at_strip_ppi);
  CHECK(g_back.frames[0].scan_or_0 == 1 &&
        g_back.frames[1].scan_or_0 == 0 &&
        g_back.frames[2].scan_or_0 == 2);
  CHECK(ft_validate_job(&g_back, &ft_lens_default, &e) == 0);
}

static void test_every_frame_at_strip_ppi_writes_its_no(void) {
  ft_err e;
  char buf[4096];
  make_job_with_scans(&g_job);
  g_job.every_frame_at_strip_ppi = false;
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(strstr(buf, "\nevery_frame_at_strip_ppi = no\n") != NULL);
  CHECK(read_text(&g_back, buf, &e) == 0);
  CHECK(g_back.every_frame_at_strip_ppi == false);
  g_job.every_frame_at_strip_ppi = true;
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(read_text(&g_back, buf, &e) == 0);
  CHECK(g_back.every_frame_at_strip_ppi == true);
}

static void test_an_ordinary_job_writes_no_target_and_no_scan_keys(void) {
  char buf[4096];
  make_two_frame_job(&g_job);
  write_to_buffer(&g_job, buf, sizeof buf);
  CHECK(!strstr(buf, "target_px") && !strstr(buf, "\nscan = "));
}

static void test_scan_rules_ppi_bin_probe_order_and_no_split(void) {
  ft_job* b = &g_back;
  ft_err e;
  read_back_job_with_scans(b);
  b->frames[2].scan_or_0 = 0;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "without a scan number") != NULL);
  b->frames[2].scan_or_0 = 2;
  b->frames[2].bin_or_0_fastest = 2;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == 0);
  b->frames[2].scan_or_0 = 1;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "differ") != NULL);
  b->frames[2].bin_or_0_fastest = 1;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == 0);
  b->frames[2].has_focus_probe_before_window = true;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "differ in focus_probe") != NULL);
  b->frames[2].has_focus_probe_before_window = false;
  b->frames[2].prefers_speed_over_dmax = true;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "differ in fastest") != NULL);
  b->frames[2].prefers_speed_over_dmax = false;
  b->frames[2].wants_hdr = true;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "differ in hdr") != NULL);
  b->frames[2].wants_hdr = false;
  b->frames[1].is_included = 1;
  b->frames[1].scan_or_0 = 2;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "split") != NULL);
  b->frames[1].is_included = 0;
  b->frames[0].along_start_mm = 50;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "follow the strip") != NULL);
  b->frames[0].along_start_mm = 3;
  b->target_long_side_pixels_or_0 = 0;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "scan without target_px") != NULL);
}

static void test_target_and_scan_reader_limits(void) {
  ft_err e;
  CHECK(read_text(&g_back, "[strip]\nholder = 24x217\ntarget_px = 50\n", &e) ==
        -1);
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\n"
                  "every_frame_at_strip_ppi = maybe\n",
                  &e) == -1);
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\n[frame 1]\nppi = 1500\n"
                  "window = 50 4 36 24\nscan = -1\n",
                  &e) == -1);
}

static void test_frame_target_is_written_only_when_set_one_target_per_scan(
  void) {
  ft_job* b = &g_back;
  ft_err e;
  char buf[4096];
  make_job_with_scans(b);
  CHECK(ft_get_frame_target_long_side_pixels(b, &b->frames[0]) == 2000);
  b->frames[2].target_long_side_pixels_or_0 = 3000;
  CHECK(ft_get_frame_target_long_side_pixels(b, &b->frames[2]) == 3000);
  size_t n = ft_format_job(b, buf, sizeof buf);
  CHECK(n < sizeof buf);
  CHECK(strstr(buf,
               "scan = 2   # frames with one scan number are scanned "
               "together\ntarget_px = 3000   # this frame's "
               "target, px on its long side\n") != NULL);
  const char* frame_section = strstr(buf, "[frame");
  const char* first_target = strstr(frame_section, "target_px");
  CHECK(strstr(first_target + 1, "target_px") == NULL);
  ft_job* d = &g_job;
  CHECK(ft_parse_job(d, buf, n, &e) == 0);
  CHECK(d->frames[0].target_long_side_pixels_or_0 == 0 &&
        d->frames[2].target_long_side_pixels_or_0 == 3000);
  CHECK(ft_validate_job(d, &ft_lens_default, &e) == 0);
  d->frames[0].scan_or_0 = 2;
  CHECK(ft_validate_job(d, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message,
               "(frame 3): frames of scan 2 differ in "
               "target_px") != NULL);
  d->frames[0].target_long_side_pixels_or_0 = 3000;
  CHECK(ft_validate_job(d, &ft_lens_default, &e) == 0);
  d->target_long_side_pixels_or_0 = 0;
  d->frames[0].scan_or_0 = d->frames[2].scan_or_0 = 0;
  CHECK(ft_validate_job(d, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message,
               "(frame 1): frame target_px without target_px in "
               "[strip]") != NULL);
}

static void test_frame_target_below_the_range_names_its_line(void) {
  ft_err e;
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\ntarget_px = 2000\n[frame 1]\n"
                  "ppi = 1500\nwindow = 50 4 36 24\ntarget_px = 50\n",
                  &e) == -1 &&
        strcmp(e.message, "line 7: bad value for target_px: 50") == 0);
}

static void test_job_without_bin_keys_scans_with_the_fastest_bin(void) {
  ft_job* b = &g_back;
  ft_err e;
  CHECK(read_text(b,
                  "[strip]\nholder = 24x217\n[frame 1]\nppi = 2000\n"
                  "window = 50 4 36 24\n",
                  &e) == 0);
  CHECK(b->frames[0].bin_or_0_fastest == 0 &&
        ft_get_frame_bin(&b->frames[0], FT_SCALE_MAX_PPI) == 3);
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == 0);
  b->frames[0].bin_or_0_fastest = 1;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == 0);
  b->frames[0].bin_or_0_fastest = 6;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "bin 6") != NULL);
  CHECK(read_text(b,
                  "[strip]\nholder = 24x217\n[frame 1]\nppi = 2000\nbin = 13\n"
                  "window = 50 4 36 24\n",
                  &e) == -1);
}

static void test_parse_errors_carry_the_line_number(void) {
  ft_err e;
  CHECK(read_text(&g_back, "[strip]\nholder = 24x217\nbogus = 1\n", &e) == -1);
  CHECK(strstr(e.message, "line 3") != NULL);
  CHECK(read_text(&g_back, "[strip]\n[frame 1]\nppi = fast\n", &e) == -1);
  CHECK(strstr(e.message, "line 3") != NULL);
  CHECK(read_text(&g_back, "ppi = 2000\n", &e) == -1);
}

static void test_validation_checks_holder_ppi_window_and_optics(void) {
  ft_job* a = &g_job;
  ft_job* b = &g_back;
  ft_err e;
  make_two_frame_job(a);
  CHECK(ft_validate_job(a, &ft_lens_default, &e) == 0);
  *b = *a;
  b->frames[0].output_ppi = 6400;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "frame 1") != NULL);
  *b = *a;
  b->frames[0].along_start_mm = 200;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  *b = *a;
  b->frames[1].output_ppi = 6400;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == 0);
  *b = *a;
  strcpy(b->holder_type, "60x180");
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  *b = *a;
  b->focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  b->shifted_focus_offset_steps = 900000;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
}

static void test_crlf_lines_are_read(void) {
  ft_err e;
  CHECK(read_text(&g_back,
                  "[strip]\r\nholder = 24x217\r\n[frame 1]\r\nppi = 2000\r\n"
                  "window = 1 2 3 4\r\n",
                  &e) == 0 &&
        g_back.frame_count == 1);
}

static void test_long_comment_line_is_too_long(void) {
  ft_err e;
  char big[400] = "[strip]\nholder = 24x217\n# ";
  memset(big + 26, 'x', 300);
  strcpy(big + 326, "\n");
  CHECK(read_text(&g_back, big, &e) == -1);
  CHECK(strstr(e.message, "line 3") && strstr(e.message, "too long"));
}

#define GOOD "[strip]\nholder = 24x217\n"
#define FR "[frame 1]\nppi = 2000\nwindow = 1 2 3 4\n"

static void test_malformed_files_are_refused(void) {
  ft_err e;
  CHECK(read_text(&g_back, GOOD FR "[frame 1]\nppi = 2000\nwindow = 1 2 3 4\n",
                  &e) == -1 &&
        strstr(e.message, "repeated"));
  CHECK(read_text(&g_back,
                  GOOD "[frame 1 junk]\nppi = 2000\nwindow = 1 2 3 4\n",
                  &e) == -1);
  CHECK(read_text(&g_back, GOOD "[frame 0]\nppi = 2000\nwindow = 1 2 3 4\n",
                  &e) == -1);
  CHECK(read_text(&g_back, GOOD "[frame 1]\nppi = 2000\nwindow = nan 2 3 4\n",
                  &e) == -1 &&
        strstr(e.message, "line 5"));
  CHECK(read_text(&g_back, GOOD "[frame 1]\nppi = inf\nwindow = 1 2 3 4\n",
                  &e) == -1);
  CHECK(read_text(&g_back, GOOD "[frame 1]\nppi = 2000\nwindow = 1 2 3 4 5\n",
                  &e) == -1);
  CHECK(read_text(&g_back, GOOD "[frame 1]\nppi = 2000\n", &e) == -1 &&
        strstr(e.message, "no window"));
  CHECK(read_text(&g_back, GOOD "[frame 1]\nwindow = 1 2 3 4\n", &e) == -1 &&
        strstr(e.message, "no ppi"));
  CHECK(read_text(&g_back, "[strip]\n" FR, &e) == -1 &&
        strstr(e.message, "no holder"));
  CHECK(read_text(&g_back, FR, &e) == -1);
  CHECK(read_text(&g_back, "", &e) == -1 && strstr(e.message, "[strip]"));
  CHECK(read_text(&g_back, GOOD "[strip]\n", &e) == -1 &&
        strstr(e.message, "line 3"));
  CHECK(read_text(&g_back, GOOD "film = slide\nfilm = slide\n", &e) == -1 &&
        strstr(e.message, "duplicate key"));
  CHECK(read_text(&g_back, GOOD "focus_offset = 99999999999999999999\n", &e) ==
        -1);
}

static void test_hash_starts_a_comment_after_a_value(void) {
  ft_err e;
  CHECK(read_text(&g_back, GOOD "film = slide  # comment\n" FR, &e) == 0 &&
        g_back.film == FT_FILM_SLIDE);
}

static void test_validation_refuses_offsets_tilt_nan_and_no_frames(void) {
  ft_job* a = &g_job;
  ft_job* b = &g_back;
  ft_err e;
  make_two_frame_job(a);
  *b = *a;
  b->focus_mode = FT_FOCUS_PER_FRAME;
  b->frames[0].measured_focus_offset_steps = 900000;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  *b = *a;
  b->frames[0].measured_focus_offset_steps = -2000000000L;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  *b = *a;
  b->frames[0].tilt_degrees = 60;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  *b = *a;
  b->frames[0].along_length_mm = NAN;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1);
  *b = *a;
  b->frame_count = 0;
  CHECK(ft_validate_job(b, &ft_lens_default, &e) == -1 &&
        strstr(e.message, "no frames"));
}

static const char GOLDEN[] =
  "[strip]\n"
  "holder = 24x217\n"
  "film = negative\n"
  "focus = shifted\n"
  "focus_offset = -1200\n"
  "film_base = 0.2512 0.6000 0.9123   # D r g b: unexposed film\n"
  "target_px = 2450   # target: px on each frame's long side\n"
  "every_frame_at_strip_ppi = yes\n"
  "\n"
  "[frame 1]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729.5\n"
  "bin = 2   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729.5 ppi (time, light): 3: 96 s 1.3x "
  "| "
  "2: 139 s 2.1x | 1: 268 s 4.0x\n"
  "window = 4.100 1.600 36.200 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.12\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "scan = 1   # frames with one scan number are scanned together\n"
  "\n"
  "[frame 7]\n"
  "type = half\n"
  "include = no\n"
  "ppi = 6300\n"
  "bin = 0   # 0 = fastest; smaller = more light, slower\n"
  "window = 42.000 4.100 18.000 24.000   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = yes\n"
  "straighten = yes\n"
  "confidence = low\n"
  "focus_offset = -800\n"
  "done = yes\n"
  "scan = 2   # frames with one scan number are scanned together\n";

static const char GOLDEN_WRITTEN_BEFORE_THE_GLOSSARY_KEYS[] =
  "[strip]\n"
  "holder = 24x217\n"
  "film = negative\n"
  "focus = shifted\n"
  "focus_offset = -1200\n"
  "film_base = 0.2512 0.6000 0.9123   # D r g b: unexposed film\n"
  "share = 2450   # scan to share: px on each frame's long side\n"
  "hf_half_res = yes\n"
  "\n"
  "[frame 1]\n"
  "type = full\n"
  "include = yes\n"
  "ppi = 1729.5\n"
  "bin = 2   # 0 = fastest; smaller = more light, slower\n"
  "# bin options at 1729.5 ppi (time, light): 3: 96 s 1.3x "
  "| "
  "2: 139 s 2.1x | 1: 268 s 4.0x\n"
  "window = 4.100 1.600 36.200 24.400   # y0 x0 length width, mm\n"
  "tilt = 0.12\n"
  "sprockets = no\n"
  "straighten = no\n"
  "confidence = high\n"
  "focus_offset = 0\n"
  "done = no\n"
  "group = 1   # window: frames of one group scan together\n"
  "share_px = 2450\n"
  "\n"
  "[frame 7]\n"
  "type = half\n"
  "include = no\n"
  "ppi = 6300\n"
  "bin = 0   # 0 = fastest; smaller = more light, slower\n"
  "window = 42.000 4.100 18.000 24.000   # y0 x0 length width, mm\n"
  "tilt = 0.00\n"
  "sprockets = yes\n"
  "straighten = yes\n"
  "confidence = low\n"
  "focus_offset = -800\n"
  "done = yes\n"
  "group = 2   # window: frames of one group scan together\n";

static void make_golden_job(ft_job* g) {
  memset(g, 0, sizeof *g);
  strcpy(g->holder_type, "24x217");
  g->film = FT_FILM_NEGATIVE;
  g->focus_mode = FT_FOCUS_SHIFTED_FROM_MEASURED;
  g->shifted_focus_offset_steps = -1200;
  g->has_film_base = 1;
  g->base_or_slide_black_density[0] = 0.2512;
  g->base_or_slide_black_density[1] = 0.6;
  g->base_or_slide_black_density[2] = 0.91234;
  g->target_long_side_pixels_or_0 = 2450;
  g->every_frame_at_strip_ppi = 1;
  g->frame_count = 2;
  g->frames[0].number = 1;
  g->frames[0].type = FT_FRAME_FULL;
  g->frames[0].is_included = 1;
  g->frames[0].output_ppi = 1729.5;
  g->frames[0].bin_or_0_fastest = 2;
  g->frames[0].along_start_mm = 4.1;
  g->frames[0].across_start_mm = 1.6;
  g->frames[0].along_length_mm = 36.2;
  g->frames[0].across_width_mm = 24.4;
  g->frames[0].tilt_degrees = 0.12;
  g->frames[0].scan_or_0 = 1;
  g->frames[1].number = 7;
  g->frames[1].type = FT_FRAME_HALF;
  g->frames[1].is_included = 0;
  g->frames[1].output_ppi = 6300;
  g->frames[1].along_start_mm = 42;
  g->frames[1].across_start_mm = 4.1;
  g->frames[1].along_length_mm = 18;
  g->frames[1].across_width_mm = 24;
  g->frames[1].has_sprockets_in_window = 1;
  g->frames[1].should_straighten = 1;
  g->frames[1].is_detection_unsure = 1;
  g->frames[1].measured_focus_offset_steps = -800;
  g->frames[1].was_scanned = 1;
  g->frames[1].scan_or_0 = 2;
}

static void test_buffer_writer_matches_the_golden_and_the_stream_writer(void) {
  static char buf[8192], buf2[8192];
  make_golden_job(&g_job);
  size_t n = ft_format_job(&g_job, buf, sizeof buf);
  CHECK(n == sizeof GOLDEN - 1 && strcmp(buf, GOLDEN) == 0);
  size_t n2 = write_to_buffer(&g_job, buf2, sizeof buf2);
  CHECK(n2 == n && strcmp(buf2, GOLDEN) == 0);
}

static void test_format_too_small_returns_the_length_and_cuts_the_text(void) {
  char small[16];
  make_golden_job(&g_job);
  size_t n = sizeof GOLDEN - 1;
  CHECK(ft_format_job(&g_job, small, sizeof small) == n);
  CHECK(strlen(small) == sizeof small - 1 &&
        memcmp(small, GOLDEN, sizeof small - 1) == 0);
  CHECK(ft_format_job(&g_job, NULL, 0) == n);
}

static void test_a_bad_frame_type_writes_nothing(void) {
  static char buf2[8192];
  make_golden_job(&g_back);
  g_back.frames[1].type = (ft_frame_type)9;
  CHECK(ft_format_job(&g_back, buf2, sizeof buf2) == FT_JOB_FIELD_OUT_OF_RANGE);
  FILE* f = tmpfile();
  CHECK(write_job(&g_back, f) == -1);
  fclose(f);
}

static void test_parse_reads_exactly_n_bytes_and_round_trips_byte_stable(void) {
  static char buf2[8192];
  ft_err e;
  size_t n = sizeof GOLDEN - 1;
  memcpy(buf2, GOLDEN, n);
  buf2[n] = 'X';
  CHECK(ft_parse_job(&g_back, buf2, n, &e) == 0);
  CHECK(g_back.frame_count == 2 &&
        g_back.frames[1].number == 7 &&
        g_back.frames[1].scan_or_0 == 2 &&
        g_back.target_long_side_pixels_or_0 == 2450 &&
        g_back.every_frame_at_strip_ppi);
  CHECK(ft_format_job(&g_back, buf2, sizeof buf2) == n &&
        strcmp(buf2, GOLDEN) == 0);
  CHECK(read_text(&g_back, GOLDEN, &e) == 0 && g_back.frames[1].was_scanned);
}

static void test_a_job_file_with_the_older_keys_still_loads(void) {
  ft_err e;
  CHECK(read_text(&g_back, GOLDEN_WRITTEN_BEFORE_THE_GLOSSARY_KEYS, &e) == 0);
  CHECK(g_back.target_long_side_pixels_or_0 == 2450 &&
        g_back.every_frame_at_strip_ppi &&
        g_back.frames[0].scan_or_0 == 1 &&
        g_back.frames[0].target_long_side_pixels_or_0 == 2450 &&
        g_back.frames[1].scan_or_0 == 2);
  CHECK(ft_validate_job(&g_back, &ft_lens_default, &e) == 0);
  g_back.frames[0].target_long_side_pixels_or_0 = 0;
  static char buf[8192];
  CHECK(ft_format_job(&g_back, buf, sizeof buf) == sizeof GOLDEN - 1 &&
        strcmp(buf, GOLDEN) == 0);
}

static void test_an_older_key_next_to_its_new_word_is_a_duplicate(void) {
  ft_err e;
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\ntarget_px = 2000\n"
                  "share = 2000\n",
                  &e) == -1 &&
        strcmp(e.message, "line 4: duplicate key share") == 0);
  CHECK(read_text(&g_back,
                  "[strip]\nholder = 24x217\n[frame 1]\nppi = 1500\n"
                  "window = 50 4 36 24\ngroup = 1\nscan = 1\n",
                  &e) == -1 &&
        strcmp(e.message, "line 7: duplicate key scan") == 0);
}

static void test_buffer_parse_errors_name_the_line(void) {
  ft_err e;
  CHECK(ft_parse_job(&g_back, "[strip]\nholder = 24x217\nbogus = 1\n", 34,
                     &e) == -1 &&
        strcmp(e.message, "line 3: unknown key bogus") == 0);
  CHECK(ft_parse_job(&g_back, "", 0, &e) == -1 &&
        strcmp(e.message, "no [strip] section") == 0);
}

static void test_a_last_line_without_newline_is_read(void) {
  ft_err e;
  const char* t = "[strip]\nholder = 24x217\nfilm = slide";
  CHECK(ft_parse_job(&g_back, t, strlen(t), &e) == 0 &&
        g_back.film == FT_FILM_SLIDE);
}

static void test_line_of_255_characters_is_too_long_254_is_fine(void) {
  ft_err e;
  static char t[600];
  size_t k;
  strcpy(t, "[strip]\nholder = 24x217\n");
  k = strlen(t);
  memset(t + k, ' ', 254 - 12);
  memcpy(t + k + 254 - 12, "film = slide", 12);
  t[k + 254] = '\n';
  CHECK(ft_parse_job(&g_back, t, k + 255, &e) == 0);
  memmove(t + k + 1, t + k, 255);
  t[k] = ' ';
  CHECK(ft_parse_job(&g_back, t, k + 256, &e) == -1 &&
        strcmp(e.message, "line 3: too long") == 0);
}

static void test_a_nul_inside_the_text_is_refused(void) {
  ft_err e;
  static const char t[] = "[strip]\nholder = 24x217\0junk\n";
  CHECK(ft_parse_job(&g_back, t, sizeof t - 1, &e) == -1 &&
        strcmp(e.message, "line 2: NUL byte") == 0);
}

static void test_probe_is_written_only_when_set_and_read_back(void) {
  static ft_job probe_job, back;
  static char probe_text[8192];
  memset(&probe_job, 0, sizeof probe_job);
  snprintf(probe_job.holder_type, sizeof probe_job.holder_type, "24x217");
  probe_job.film = FT_FILM_NEGATIVE;
  probe_job.next_frame_number = 3;
  probe_job.frame_count = 2;
  for(uint32_t i = 0; i < 2; i++) {
    ft_job_frame* f = &probe_job.frames[i];
    f->number = i + 1;
    f->type = FT_FRAME_FULL;
    f->is_included = true;
    f->output_ppi = 2000;
    f->along_start_mm = 4 + 38.0 * i;
    f->across_start_mm = 4;
    f->along_length_mm = 36;
    f->across_width_mm = 24;
  }
  probe_job.frames[1].has_focus_probe_before_window = true;
  size_t length = ft_format_job(&probe_job, probe_text, sizeof probe_text);
  CHECK(length < sizeof probe_text);
  const char* second = strstr(probe_text, "[frame 2]");
  CHECK(second != NULL);
  const char* probe_yes = strstr(probe_text, "\nfocus_probe = yes");
  CHECK(probe_yes > second);
  CHECK(strstr(probe_text, "\nfocus_probe = ") == probe_yes);
  ft_err e;
  CHECK(ft_parse_job(&back, probe_text, length, &e) == 0);
  CHECK(back.frames[0].has_focus_probe_before_window == false &&
        back.frames[1].has_focus_probe_before_window == true);
  char* bad = strstr(probe_text, "focus_probe = yes");
  memcpy(bad, "focus_probe = ys ", 17);
  CHECK(ft_parse_job(&back, probe_text, length, &e) == -1);
}

static void test_fastest_is_written_only_when_set_and_read_back(void) {
  static ft_job fast_job, back;
  static char fast_text[8192];
  memset(&fast_job, 0, sizeof fast_job);
  snprintf(fast_job.holder_type, sizeof fast_job.holder_type, "24x217");
  fast_job.film = FT_FILM_NEGATIVE;
  fast_job.next_frame_number = 3;
  fast_job.frame_count = 2;
  for(uint32_t i = 0; i < 2; i++) {
    ft_job_frame* f = &fast_job.frames[i];
    f->number = i + 1;
    f->type = FT_FRAME_FULL;
    f->is_included = true;
    f->output_ppi = 2000;
    f->along_start_mm = 4 + 38.0 * i;
    f->across_start_mm = 4;
    f->along_length_mm = 36;
    f->across_width_mm = 24;
  }
  fast_job.frames[1].prefers_speed_over_dmax = true;
  size_t length = ft_format_job(&fast_job, fast_text, sizeof fast_text);
  CHECK(length < sizeof fast_text);
  const char* second = strstr(fast_text, "[frame 2]");
  CHECK(second != NULL);
  const char* fast_yes = strstr(fast_text, "\nfastest = yes");
  CHECK(fast_yes > second);
  CHECK(strstr(fast_text, "\nfastest = ") == fast_yes);
  ft_err e;
  CHECK(ft_parse_job(&back, fast_text, length, &e) == 0);
  CHECK(back.frames[0].prefers_speed_over_dmax == false &&
        back.frames[1].prefers_speed_over_dmax == true);
}

static void test_hdr_is_written_only_when_set_and_read_back(void) {
  static ft_job hdr_job, back;
  static char hdr_text[8192];
  memset(&hdr_job, 0, sizeof hdr_job);
  snprintf(hdr_job.holder_type, sizeof hdr_job.holder_type, "24x217");
  hdr_job.film = FT_FILM_NEGATIVE;
  hdr_job.next_frame_number = 3;
  hdr_job.frame_count = 2;
  for(uint32_t i = 0; i < 2; i++) {
    ft_job_frame* f = &hdr_job.frames[i];
    f->number = i + 1;
    f->type = FT_FRAME_FULL;
    f->is_included = true;
    f->output_ppi = 2000;
    f->along_start_mm = 4 + 38.0 * i;
    f->across_start_mm = 4;
    f->along_length_mm = 36;
    f->across_width_mm = 24;
  }
  hdr_job.frames[1].wants_hdr = true;
  size_t length = ft_format_job(&hdr_job, hdr_text, sizeof hdr_text);
  CHECK(length < sizeof hdr_text);
  const char* second = strstr(hdr_text, "[frame 2]");
  CHECK(second != NULL);
  const char* hdr_yes = strstr(hdr_text, "\nhdr = yes");
  CHECK(hdr_yes > second);
  CHECK(strstr(hdr_text, "\nhdr = ") == hdr_yes);
  ft_err e;
  CHECK(ft_parse_job(&back, hdr_text, length, &e) == 0);
  CHECK(back.frames[0].wants_hdr == false && back.frames[1].wants_hdr == true);
}

static void test_56_mm_frame_fits_3x6x6_not_24x217(void) {
  ft_err e;
  make_two_frame_job(&g_job);
  g_job.frames[0].along_start_mm = 4;
  g_job.frames[0].along_length_mm = 56;
  g_job.frames[0].across_start_mm = 0.8;
  g_job.frames[0].across_width_mm = 56;
  strcpy(g_job.holder_type, "3x6x6");
  CHECK(ft_validate_job(&g_job, &ft_lens_default, &e) == 0);
  strcpy(g_job.holder_type, "24x217");
  CHECK(ft_validate_job(&g_job, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message, "window outside the holder") != NULL);
  strcpy(g_job.holder_type, "3x6x6");
  g_job.frames[0].output_ppi = 4000;
  CHECK(ft_validate_job(&g_job, &ft_lens_default, &e) == -1);
  CHECK(strstr(e.message,
               "ppi 4000 not supported on 3x6x6 (scale ceiling 3524)") != NULL);
}

int main(void) {
  load_repo_holders();
  test_job_round_trips_through_a_stream();
  test_bin_0_scans_with_the_fastest_bin();
  test_user_type_is_written_and_read_back_as_user();
  test_next_frame_is_written_only_above_highest_plus_one();
  test_next_frame_in_use_takes_the_one_past_the_highest();
  test_next_frame_of_a_strip_without_frames_is_1();
  test_bin_is_written_read_back_and_its_options_listed();
  test_film_base_round_trips_and_absent_means_not_set();
  test_film_base_is_three_densities_from_0_to_4_5();
  test_target_and_scan_keys_round_trip();
  test_every_frame_at_strip_ppi_writes_its_no();
  test_an_ordinary_job_writes_no_target_and_no_scan_keys();
  test_scan_rules_ppi_bin_probe_order_and_no_split();
  test_target_and_scan_reader_limits();
  test_frame_target_is_written_only_when_set_one_target_per_scan();
  test_frame_target_below_the_range_names_its_line();
  test_job_without_bin_keys_scans_with_the_fastest_bin();
  test_parse_errors_carry_the_line_number();
  test_validation_checks_holder_ppi_window_and_optics();
  test_crlf_lines_are_read();
  test_long_comment_line_is_too_long();
  test_malformed_files_are_refused();
  test_hash_starts_a_comment_after_a_value();
  test_validation_refuses_offsets_tilt_nan_and_no_frames();
  test_buffer_writer_matches_the_golden_and_the_stream_writer();
  test_a_job_file_with_the_older_keys_still_loads();
  test_an_older_key_next_to_its_new_word_is_a_duplicate();
  test_format_too_small_returns_the_length_and_cuts_the_text();
  test_a_bad_frame_type_writes_nothing();
  test_parse_reads_exactly_n_bytes_and_round_trips_byte_stable();
  test_buffer_parse_errors_name_the_line();
  test_a_last_line_without_newline_is_read();
  test_line_of_255_characters_is_too_long_254_is_fine();
  test_a_nul_inside_the_text_is_refused();
  test_probe_is_written_only_when_set_and_read_back();
  test_fastest_is_written_only_when_set_and_read_back();
  test_hdr_is_written_only_when_set_and_read_back();
  test_56_mm_frame_fits_3x6x6_not_24x217();
  return TEST_DONE();
}
