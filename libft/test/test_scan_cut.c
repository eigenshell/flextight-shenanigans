/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"
#include "ft_scan_cut.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

static const char WINDOW_TXT[] =
  "preset=crop\nppi=1500\npx=1890\nx=12\nlines=2400\ny=5787\n"
  "bin=1\nkept=2400\nfilm=slide\nholder=24x217\ntarget_px=2000\n"
  "every_frame_at_strip_ppi=1\nfilm_base=0.4120 0.6810 0.9929\n"
  "scan_frame=3 half 41.000 18.000 4.100 24.000\n"
  "scan_frame=4 half 60.000 18.000 4.100 24.000\n";

static const char WINDOW_TXT_WRITTEN_BEFORE_THE_GLOSSARY_KEYS[] =
  "preset=crop\nppi=1500\npx=1890\nx=12\nlines=2400\ny=5787\n"
  "bin=1\nkept=2400\nfilm=slide\nholder=24x217\nshare=2000\n"
  "hf_half_res=1\nfilm_base=0.4120 0.6810 0.9929\n"
  "share_frame=3 half 41.000 18.000 4.100 24.000\n"
  "share_frame=4 half 60.000 18.000 4.100 24.000\n";

static ft_scan_metadata m;
static ft_err e;
static ft_job j;
static char buf[2048];

static void test_parse_reads_the_scanners_and_the_jobs_keys(void) {
  CHECK(ft_parse_scan_metadata(WINDOW_TXT, sizeof WINDOW_TXT - 1, &m, &e) == 0);
  CHECK(m.ppi == 1500 &&
        m.pixels_per_line == 1890 &&
        m.first_output_pixel_across == 12 &&
        m.first_line_along == 5787 &&
        m.planned_lines_or_0 == 2400);
  CHECK(
    m.bin == 1 && m.film == FT_FILM_SLIDE && m.target_long_side_pixels == 2000);
  CHECK(
    m.every_frame_at_strip_ppi == 1 && m.has_film_base && m.frame_count == 2);
  CHECK_NEAR(m.film_base_density[2], 0.9929, 1e-9);
  CHECK(m.preview_frames[1].job_frame_number == 4 &&
        m.preview_frames[1].type == FT_FRAME_HALF);
  CHECK_NEAR(m.preview_frames[1].along_start_mm, 60, 1e-9);
  CHECK_NEAR(m.preview_frames[1].width_mm, 24, 1e-9);
}

static void test_scan_metadata_with_the_older_keys_still_loads(void) {
  ft_scan_metadata older;
  CHECK(ft_parse_scan_metadata(WINDOW_TXT, sizeof WINDOW_TXT - 1, &m, &e) == 0);
  CHECK(ft_parse_scan_metadata(
          WINDOW_TXT_WRITTEN_BEFORE_THE_GLOSSARY_KEYS,
          sizeof WINDOW_TXT_WRITTEN_BEFORE_THE_GLOSSARY_KEYS - 1, &older,
          &e) == 0);
  CHECK(memcmp(&older, &m, sizeof m) == 0);
}

static void test_crlf_line_endings_parse_the_same(void) {
  char crlf[sizeof WINDOW_TXT * 2];
  size_t length = 0;
  for(size_t i = 0; i + 1 < sizeof WINDOW_TXT; i++) {
    if(WINDOW_TXT[i] == '\n') crlf[length++] = '\r';
    crlf[length++] = WINDOW_TXT[i];
  }
  ft_scan_metadata from_crlf;
  CHECK(ft_parse_scan_metadata(crlf, length, &from_crlf, &e) == 0);
  CHECK(from_crlf.ppi == 1500 && from_crlf.frame_count == 2);
  CHECK(strcmp(from_crlf.holder, "24x217") == 0);
}

static void test_user_type_word_reads_through_scan_frame(void) {
  char text[256];
  ft_scan_metadata window;
  snprintf(text, sizeof text,
           "ppi=1729\npx=666\nx=2\ny=0\nbin=1\ntarget_px=2000\n"
           "every_frame_at_strip_ppi=1\nscan_frame=7 user 4.000 36.000 1.600 "
           "24.400\n");
  CHECK(ft_parse_scan_metadata(text, strlen(text), &window, &e) == 0);
  CHECK(window.frame_count == 1 &&
        window.preview_frames[0].type == FT_FRAME_USER_EDITED);
}

static void test_each_required_key_missing_is_refused(void) {
  static const char* req[] = {
    "ppi=", "px=", "\nx=", "\ny=", "bin=", "target_px=", "scan_frame="};
  char* p;
  for(int i = 0; i < 7; i++) {
    strcpy(buf, WINDOW_TXT);
    while((p = strstr(buf, req[i])) != NULL) {
      size_t key_start = req[i][0] == '\n' ? 1 : 0;
      p[key_start] = '#';
    }
    CHECK(ft_parse_scan_metadata(buf, strlen(buf), &m, &e) == -1);
    CHECK(strstr(e.message, "missing") || strstr(e.message, "no scan_frame"));
  }
}

static void test_bad_type_repeated_frame_or_bin_5_is_refused(void) {
  strcpy(buf, WINDOW_TXT);
  strcat(buf, "scan_frame=5 sideways 1 2 3 4\n");
  CHECK(ft_parse_scan_metadata(buf, strlen(buf), &m, &e) == -1);
  strcpy(buf, WINDOW_TXT);
  strcat(buf, "scan_frame=3 half 1.000 18.000 4.100 24.000\n");
  CHECK(ft_parse_scan_metadata(buf, strlen(buf), &m, &e) == -1);
  CHECK(strstr(e.message, "listed twice") != NULL);
  strcpy(buf, WINDOW_TXT);
  strcat(buf, "bin=5\n");
  CHECK(ft_parse_scan_metadata(buf, strlen(buf), &m, &e) == -1);
}

static void test_a_frame_beyond_any_holder_is_refused(void) {
  const char* far[] = {
    "scan_frame=5 full 10 1e300 0 30\n", "scan_frame=5 full 1e300 30 0 30\n",
    "scan_frame=5 full 10 30 -1e300 30\n", "scan_frame=5 full 10 30 0 inf\n",
    "scan_frame=5 full 10 inf 0 30\n"};
  for(size_t index = 0; index < sizeof far / sizeof far[0]; index++) {
    strcpy(buf, WINDOW_TXT);
    strcat(buf, far[index]);
    CHECK(ft_parse_scan_metadata(buf, strlen(buf), &m, &e) == -1);
    CHECK(strstr(e.message, "bad scan_frame") != NULL);
  }
}

static void test_format_writes_only_the_scans_included_frames(void) {
  memset(&j, 0, sizeof j);
  strcpy(j.holder_type, "24x217");
  j.target_long_side_pixels_or_0 = 2000;
  j.frame_count = 3;
  for(int i = 0; i < 3; i++) {
    j.frames[i].number = i + 1;
    j.frames[i].type = FT_FRAME_FULL;
    j.frames[i].is_included = i != 2;
    j.frames[i].scan_or_0 = i == 0 ? 1 : 2;
    j.frames[i].along_start_mm = 4 + 38.0 * i;
    j.frames[i].along_length_mm = 36;
    j.frames[i].across_start_mm = 4.1;
    j.frames[i].across_width_mm = 24;
  }
  size_t n =
    (size_t)ft_format_scan_metadata(buf, sizeof buf, &j, 2, NULL, 0, 2000);
  CHECK(n == strlen(buf));
  CHECK(strcmp(buf,
               "film=negative\nholder=24x217\ntarget_px=2000\nevery_frame_at_"
               "strip_ppi=0\n"
               "scan_frame=2 full 42.000 36.000 4.100 24.000\n") == 0);
}

static void test_formatted_keys_parse_back_with_the_scans_own_keys(void) {
  char all[2100];
  snprintf(all, sizeof all,
           "ppi=1500\npx=1890\nx=12\ny=5787\n"
           "bin=1\n%s",
           buf);
  CHECK(ft_parse_scan_metadata(all, strlen(all), &m, &e) == 0);
  CHECK(m.frame_count == 1 &&
        m.preview_frames[0].job_frame_number == 2 &&
        m.preview_frames[0].length_mm == 36);
}

static void test_format_listed_frames_user_frame_slide_and_base(void) {
  static const int32_t listed[] = {1, 3};
  static const char want[] =
    "film=slide\nholder=24x217\ntarget_px=3000\nevery_frame_at_strip_ppi=1\n"
    "film_base=0.4100 0.6800 0.9900\n"
    "scan_frame=1 full 4.000 36.000 4.100 24.000\n"
    "scan_frame=3 user 80.000 36.000 4.100 24.000\n";
  j.film = FT_FILM_SLIDE;
  j.every_frame_at_strip_ppi = true;
  j.has_film_base = true;
  j.base_or_slide_black_density[0] = 0.41;
  j.base_or_slide_black_density[1] = 0.68;
  j.base_or_slide_black_density[2] = 0.99;
  j.frames[2].type = FT_FRAME_USER_EDITED;
  CHECK(ft_format_scan_metadata(buf, sizeof buf, &j, 0, listed, 2, 3000) ==
        (int32_t)strlen(want));
  CHECK(strcmp(buf, want) == 0);
}

static void test_format_cut_short_returns_full_length_nul_terminated(void) {
  static const int32_t listed[] = {1, 3};
  int32_t full_length =
    ft_format_scan_metadata(buf, sizeof buf, &j, 0, listed, 2, 3000);
  char want[2048];
  strcpy(want, buf);
  CHECK(ft_format_scan_metadata(buf, 10, &j, 0, listed, 2, 3000) ==
        full_length);
  CHECK(strlen(buf) == 9 && memcmp(buf, want, 9) == 0);
  CHECK(ft_format_scan_metadata(NULL, 0, &j, 0, listed, 2, 3000) ==
        full_length);
}

static void test_locate_clamps_along_to_aligned_lines_only_with_lines(void) {
  static const char txt[] =
    "ppi=1000\npx=1000\nx=1400\ny=394\nlines=500\nbin=2\ntarget_px=2000\n"
    "scan_frame=7 half 10.000 20.000 4.100 20.000\n";
  int64_t ro = FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / 2, box[FT_FRAME_BOX_COUNT];
  CHECK(ft_parse_scan_metadata(txt, sizeof txt - 1, &m, &e) == 0);
  CHECK(ft_locate_scan_frame(&m, 7, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) == 0);
  int64_t aligned_lines = 500 - 2 * ro;
  CHECK(box[FT_FRAME_BOX_FIRST_ALIGNED_ROW] == 0 &&
        box[FT_FRAME_BOX_FIRST_ALIGNED_ROW] + box[FT_FRAME_BOX_ROWS] ==
          aligned_lines);
  m.planned_lines_or_0 = 0;
  CHECK(ft_locate_scan_frame(&m, 7, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) == 0);
  int64_t frame_end_row = 1181 - 394 - ro;
  CHECK(box[FT_FRAME_BOX_FIRST_ALIGNED_ROW] + box[FT_FRAME_BOX_ROWS] ==
        frame_end_row);
  m.planned_lines_or_0 = 2000;
  CHECK(ft_locate_scan_frame(&m, 7, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) == 0);
  CHECK(box[FT_FRAME_BOX_FIRST_ALIGNED_ROW] + box[FT_FRAME_BOX_ROWS] ==
        frame_end_row);
}

static void test_locate_refuses_an_unlisted_frame_and_a_box_under_8_px(void) {
  static const char txt[] =
    "ppi=1000\npx=1000\nx=1400\ny=394\nlines=500\nbin=2\ntarget_px=2000\n"
    "scan_frame=7 half 10.000 20.000 4.100 20.000\n"
    "scan_frame=8 half 12.000 0.100 4.100 20.000\n";
  int64_t box[FT_FRAME_BOX_COUNT];
  CHECK(ft_parse_scan_metadata(txt, sizeof txt - 1, &m, &e) == 0);
  CHECK(ft_locate_scan_frame(&m, 7, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) == 0);
  CHECK(ft_locate_scan_frame(&m, 9, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) ==
        -1);
  CHECK(ft_locate_scan_frame(&m, 8, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) ==
        -1);
}

static void test_the_recorded_centre_places_the_columns(void) {
  static const char txt[] =
    "ppi=1500\npx=3000\nx=2900\ny=590\nlines=4000\nbin=1\nccd_centre=3905\n"
    "target_px=2000\nscan_frame=1 full 12.000 24.000 2.000 20.000\n";
  int64_t recorded[FT_FRAME_BOX_COUNT], not_recorded[FT_FRAME_BOX_COUNT];
  CHECK(ft_parse_scan_metadata(txt, sizeof txt - 1, &m, &e) == 0);
  CHECK(m.ccd_centre_pixel_or_0_not_recorded == 3905);
  CHECK(ft_locate_scan_frame(&m, 1, 4000, recorded, &e) == 0);
  m.ccd_centre_pixel_or_0_not_recorded = 0;
  CHECK(ft_locate_scan_frame(&m, 1, 3905, not_recorded, &e) == 0);
  CHECK(memcmp(recorded, not_recorded, sizeof recorded) == 0);
  CHECK(ft_locate_scan_frame(&m, 1, 4000, not_recorded, &e) == 0);
  CHECK(not_recorded[FT_FRAME_BOX_FIRST_COLUMN] -
          recorded[FT_FRAME_BOX_FIRST_COLUMN] ==
        71);
}

static void test_3x6x6_frame_columns_use_the_offset(void) {
  static const char txt[] =
    "ppi=3000\npx=7000\nx=478\ny=1181\nlines=7100\nbin=1\n"
    "holder=3x6x6\ntarget_px=2000\n"
    "scan_frame=1 full 12.000 56.000 2.000 53.000\n";
  int64_t box[FT_FRAME_BOX_COUNT];
  CHECK(ft_parse_scan_metadata(txt, sizeof txt - 1, &m, &e) == 0);
  CHECK(ft_locate_scan_frame(&m, 1, FT_DEFAULT_CCD_CENTRE_PIXEL, box, &e) == 0);
  CHECK(box[FT_FRAME_BOX_FIRST_COLUMN] == 248);
  int64_t end_column =
    box[FT_FRAME_BOX_FIRST_COLUMN] + box[FT_FRAME_BOX_COLUMNS];
  CHECK(end_column >= 6504 && end_column <= 6506);
}

int main(void) {
  load_repo_holders();
  test_parse_reads_the_scanners_and_the_jobs_keys();
  test_scan_metadata_with_the_older_keys_still_loads();
  test_crlf_line_endings_parse_the_same();
  test_user_type_word_reads_through_scan_frame();
  test_each_required_key_missing_is_refused();
  test_bad_type_repeated_frame_or_bin_5_is_refused();
  test_a_frame_beyond_any_holder_is_refused();
  test_format_writes_only_the_scans_included_frames();
  test_formatted_keys_parse_back_with_the_scans_own_keys();
  test_format_listed_frames_user_frame_slide_and_base();
  test_format_cut_short_returns_full_length_nul_terminated();
  test_locate_clamps_along_to_aligned_lines_only_with_lines();
  test_locate_refuses_an_unlisted_frame_and_a_box_under_8_px();
  test_the_recorded_centre_places_the_columns();
  test_3x6x6_frame_columns_use_the_offset();
  return TEST_DONE();
}
