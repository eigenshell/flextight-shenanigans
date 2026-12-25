/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_calib.h"
#include "test/ftest.h"

enum { PX = 4, CL = 250, FIRST_TABLE_PIXEL = 143 };
static unsigned short cal[CL * PX * 3];
static float dark[PX * 3], white[PX * 3];

static void test_split_of_a_3150_ppi_calibration(void) {
  ft_err e;
  int l, i;
  for(l = 0; l < CL; l++)
    for(i = 0; i < PX * 3; i++)
      cal[l * PX * 3 + i] = (unsigned short)(l < 188   ? 300 + l % 3
                                             : l < 200 ? 3600
                                             : l < 202 ? 2000
                                                       : 3600);
  CHECK(ft_split_calibration(cal, CL, PX, dark, white, &e) == 0);
  CHECK_NEAR(dark[0], 300.995, 0.01);
  CHECK_NEAR(white[5], 3600, 1e-3);
}

static void test_half_lit_transition_line_is_neither_dark_nor_white(void) {
  ft_err e;
  int l, i;
  for(l = 0; l < CL; l++)
    for(i = 0; i < PX * 3; i++)
      cal[l * PX * 3 + i] = (unsigned short)(l < 194   ? 300
                                             : l < 195 ? 564
                                                       : 3600);
  CHECK(ft_split_calibration(cal, CL, PX, dark, white, &e) == 0);
  CHECK_NEAR(dark[0], 300, 1e-3);
  CHECK_NEAR(white[0], 3600, 1e-3);
}

enum { WIDE_PX = 256, LAMP_BLOCK_PX = 64, DARK_LINES = 200, WHITE_LINES = 50 };
static uint16_t wide_cal[(DARK_LINES + WHITE_LINES) * WIDE_PX * 3];
static float wide_dark[WIDE_PX * 3], wide_white[WIDE_PX * 3];

static void fill_wide_dark_lines_at_300_and_white_at_6300(void) {
  for(uint32_t i = 0; i < (DARK_LINES + WHITE_LINES) * WIDE_PX * 3; i++)
    wide_cal[i] = i < DARK_LINES * WIDE_PX * 3 ? 300 : 6300;
}

static void light_every_other_block_of_a_line(uint32_t line, uint32_t mean_dn) {
  for(uint32_t i = 0; i < WIDE_PX * 3; i++)
    if(i / 3 / LAMP_BLOCK_PX % 2 == 1)
      wide_cal[line * WIDE_PX * 3 + i] += (uint16_t)(2 * mean_dn);
}

static void check_wide_dark_reference_is_300_everywhere(void) {
  ft_err e;
  CHECK(ft_split_calibration(wide_cal, DARK_LINES + WHITE_LINES, WIDE_PX,
                             wide_dark, wide_white, &e) == 0);
  for(uint32_t i = 0; i < WIDE_PX * 3; i++) {
    CHECK_NEAR(wide_dark[i], 300, 1e-3);
    CHECK_NEAR(wide_white[i], 6300, 1e-3);
  }
}

static void test_a_line_lit_by_50_dn_in_blocks_leaves_the_dark_reference(void) {
  static const uint32_t before_between_after[3] = {0, 100, DARK_LINES - 1};
  for(uint32_t at = 0; at < 3; at++) {
    fill_wide_dark_lines_at_300_and_white_at_6300();
    light_every_other_block_of_a_line(before_between_after[at], 50);
    check_wide_dark_reference_is_300_everywhere();
  }
}

static void test_a_lamp_fading_out_leaves_the_dark_reference(void) {
  static const uint32_t before_between_after[3] = {0, 100, DARK_LINES - 4};
  for(uint32_t at = 0; at < 3; at++) {
    fill_wide_dark_lines_at_300_and_white_at_6300();
    for(uint32_t step = 0; step < 4; step++)
      light_every_other_block_of_a_line(before_between_after[at] + step,
                                        8 - 2 * step);
    check_wide_dark_reference_is_300_everywhere();
  }
}

static void test_noisy_slowly_drifting_dark_lines_are_all_kept(void) {
  ft_err e;
  fill_wide_dark_lines_at_300_and_white_at_6300();
  for(uint32_t line = 0; line < DARK_LINES; line++) {
    uint32_t noise_0_to_4 = line * 7 % 5;
    uint32_t drift_0_to_3 = line / 50;
    for(uint32_t i = 0; i < WIDE_PX * 3; i++)
      wide_cal[line * WIDE_PX * 3 + i] +=
        (uint16_t)(noise_0_to_4 + drift_0_to_3);
  }
  CHECK(ft_split_calibration(wide_cal, DARK_LINES + WHITE_LINES, WIDE_PX,
                             wide_dark, wide_white, &e) == 0);
  CHECK_NEAR(wide_dark[0], 303.5, 1e-3);
}

static void test_split_of_a_flat_calibration_fails(void) {
  ft_err e;
  int i;
  for(i = 0; i < CL * PX * 3; i++) cal[i] = 300;
  CHECK(ft_split_calibration(cal, CL, PX, dark, white, &e) == -1);
}

static void test_split_needs_10_dark_and_10_white_lines(void) {
  ft_err e;
  int l, i;
  for(l = 0; l < 20; l++)
    for(i = 0; i < PX * 3; i++)
      cal[l * PX * 3 + i] = (unsigned short)(l < 10 ? 300 : 3600);
  CHECK(ft_split_calibration(cal, 20, PX, dark, white, &e) == 0);
  CHECK(ft_split_calibration(cal, 19, PX, dark, white, &e) == -1);
  CHECK(ft_split_calibration(cal + PX * 3, 19, PX, dark, white, &e) == -1);
}

static void test_flat_field_is_raw_less_dark_over_span_clipped_to_0_1(void) {
  unsigned short raw[3] = {1950, 100, 5000};
  float d[3] = {300, 300, 300}, w[3] = {3600, 3600, 3600}, t[3];
  ft_apply_flat_field(raw, 1, 1, d, w, t);
  CHECK_NEAR(t[0], 0.5, 1e-6);
  CHECK_NEAR(t[1], 0.0, 1e-9);
  CHECK_NEAR(t[2], 1.0, 1e-9);
}

static void test_flat_field_span_below_1_dn_counts_as_1_dn(void) {
  unsigned short raw[3] = {300, 300, 300};
  float d[3] = {299.5f, 299.5f, 299.5f}, w[3] = {299.5f, 299.6f, 299.0f}, t[3];
  ft_apply_flat_field(raw, 1, 1, d, w, t);
  CHECK_NEAR(t[0], 0.5, 1e-6);
  CHECK_NEAR(t[1], 0.5, 1e-6);
  CHECK_NEAR(t[2], 0.5, 1e-6);
}

static void test_faulty_pixels_parse_per_channel_after_each_100_0_marker(void) {
  static const char txt[] =
    "Faul Pixs\0"
    "100\t0\n1234\t+999\n100\t0\n100\t0\n2000\t+999\n"
    "77\t-12\n";
  ft_faulty_pixels faulty;
  CHECK(ft_parse_faulty_pixels(txt, sizeof txt - 1, &faulty) == 2);
  CHECK(faulty.count_per_channel[0] == 1 && faulty.ccd_pixels[0][0] == 1234);
  CHECK(faulty.count_per_channel[1] == 0);
  CHECK(faulty.count_per_channel[2] == 1 && faulty.ccd_pixels[2][0] == 2000);
}

static void test_faulty_pixels_past_64_per_channel_are_dropped(void) {
  static char txt[16 * (FT_FAULTY_PIXELS_PER_CHANNEL_MAX + 8)];
  ft_faulty_pixels faulty;
  size_t used = (size_t)snprintf(txt, sizeof txt, "Faul Pixs\n100\t0\n");
  int i;
  for(i = 0; i < FT_FAULTY_PIXELS_PER_CHANNEL_MAX + 5; i++) {
    used +=
      (size_t)snprintf(txt + used, sizeof txt - used, "%d\t+999\n", 200 + i);
  }
  CHECK(FT_FAULTY_PIXELS_PER_CHANNEL_MAX == 64);
  CHECK(ft_parse_faulty_pixels(txt, used, &faulty) ==
        FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
  CHECK(faulty.count_per_channel[0] == FT_FAULTY_PIXELS_PER_CHANNEL_MAX);
  CHECK(faulty.ccd_pixels[0][FT_FAULTY_PIXELS_PER_CHANNEL_MAX - 1] ==
        200 + FT_FAULTY_PIXELS_PER_CHANNEL_MAX - 1);
}

static void test_faulty_pixels_interpolate_from_good_neighbours(void) {
  float t[10 * 3];
  ft_faulty_pixels faulty = {.count_per_channel = {2, 0, 0}};
  int i;
  for(i = 0; i < 10; i++) t[i * 3] = i * 0.1f;
  t[4 * 3] = 9;
  t[5 * 3] = 9;
  faulty.ccd_pixels[0][0] = FIRST_TABLE_PIXEL + 4;
  faulty.ccd_pixels[0][1] = FIRST_TABLE_PIXEL + 5;
  ft_repair_faulty_pixels(t, 1, 10, &faulty, 0, 1);
  CHECK_NEAR(t[4 * 3], 0.4, 1e-6);
  CHECK_NEAR(t[5 * 3], 0.5, 1e-6);
}

static void test_align_takes_red_2k_and_green_k_lines_ahead_of_blue(void) {
  float t[6 * 3];
  int l, i;
  for(l = 0; l < 6; l++)
    for(i = 0; i < 3; i++) t[l * 3 + i] = (float)(l * 10 + i);
  CHECK(ft_align_rgb_rows(t, 6, 1, 1) == 4);
  CHECK_NEAR(t[0], 20, 1e-9);
  CHECK_NEAR(t[1], 11, 1e-9);
  CHECK_NEAR(t[2], 2, 1e-9);
  CHECK_NEAR(t[3 * 3 + 0], 50, 1e-9);
}

static float repair_lines[2 * 10 * 3];

static void fill_two_repair_lines(void) {
  int ln, j;
  for(ln = 0; ln < 2; ln++)
    for(j = 0; j < 10; j++) {
      repair_lines[(ln * 10 + j) * 3 + 0] = j * 0.1f + ln;
      repair_lines[(ln * 10 + j) * 3 + 1] = 5;
      repair_lines[(ln * 10 + j) * 3 + 2] = 6;
    }
}

static void test_faulty_pixel_left_of_the_window_is_ignored(void) {
  float* t = repair_lines;
  ft_faulty_pixels faulty = {.count_per_channel = {1, 0, 0}};
  memset(faulty.ccd_pixels, 0, sizeof faulty.ccd_pixels);
  fill_two_repair_lines();
  faulty.ccd_pixels[0][0] = 100;
  CHECK(ft_repair_faulty_pixels(t, 2, 10, &faulty, 0, 4) == 0);
  CHECK_NEAR(t[0], 0, 1e-9);
  CHECK_NEAR(t[4 * 3], 0.4, 1e-6);
}

static void test_faulty_ccd_pixel_at_bin_4_repairs_its_column_on_every_line(
  void) {
  float* t = repair_lines;
  ft_faulty_pixels faulty = {.count_per_channel = {1, 0, 0}};
  memset(faulty.ccd_pixels, 0, sizeof faulty.ccd_pixels);
  fill_two_repair_lines();
  t[3 * 3] = 9;
  t[(10 + 3) * 3] = 9;
  faulty.ccd_pixels[0][0] = FIRST_TABLE_PIXEL + 4 * 5;
  CHECK(ft_repair_faulty_pixels(t, 2, 10, &faulty, 2, 4) == 0);
  CHECK_NEAR(t[3 * 3], 0.3, 1e-6);
  CHECK_NEAR(t[(10 + 3) * 3], 1.3, 1e-6);
  CHECK_NEAR(t[3 * 3 + 1], 5, 1e-9);
  CHECK_NEAR(t[3 * 3 + 2], 6, 1e-9);
  CHECK_NEAR(t[(10 + 3) * 3 + 1], 5, 1e-9);
}

static void test_repair_refuses_bin_0(void) {
  ft_faulty_pixels faulty = {.count_per_channel = {1, 0, 0}};
  memset(faulty.ccd_pixels, 0, sizeof faulty.ccd_pixels);
  faulty.ccd_pixels[0][0] = FIRST_TABLE_PIXEL + 4 * 5;
  CHECK(ft_repair_faulty_pixels(repair_lines, 2, 10, &faulty, 0, 0) == -1);
}

static void test_faulty_edge_pixel_copies_its_one_neighbour(void) {
  float u[3 * 3];
  ft_faulty_pixels faulty = {.count_per_channel = {1, 0, 0}};
  memset(faulty.ccd_pixels, 0, sizeof faulty.ccd_pixels);
  u[0] = 7;
  u[3] = 8;
  u[6] = 9;
  faulty.ccd_pixels[0][0] = FIRST_TABLE_PIXEL;
  CHECK(ft_repair_faulty_pixels(u, 1, 3, &faulty, 0, 1) == 0);
  CHECK_NEAR(u[0], 8, 1e-9);
  faulty.ccd_pixels[0][0] = FIRST_TABLE_PIXEL + 2;
  CHECK(ft_repair_faulty_pixels(u, 1, 3, &faulty, 0, 1) == 0);
  CHECK_NEAR(u[6], 8, 1e-9);
}

static void test_all_faulty_line_stays_as_it_is(void) {
  float u[3 * 3];
  ft_faulty_pixels faulty = {.count_per_channel = {3, 0, 0}};
  memset(faulty.ccd_pixels, 0, sizeof faulty.ccd_pixels);
  u[0] = 1;
  u[3] = 2;
  u[6] = 3;
  faulty.ccd_pixels[0][0] = FIRST_TABLE_PIXEL;
  faulty.ccd_pixels[0][1] = FIRST_TABLE_PIXEL + 1;
  faulty.ccd_pixels[0][2] = FIRST_TABLE_PIXEL + 2;
  CHECK(ft_repair_faulty_pixels(u, 1, 3, &faulty, 0, 1) == 0);
  CHECK_NEAR(u[0], 1, 1e-9);
  CHECK_NEAR(u[3], 2, 1e-9);
  CHECK_NEAR(u[6], 3, 1e-9);
}

static void test_align_6_lines_of_2_pixels(void) {
  float t[6 * 2 * 3];
  int l, i, px, o;
  for(l = 0; l < 6; l++)
    for(px = 0; px < 2; px++)
      for(i = 0; i < 3; i++)
        t[(l * 2 + px) * 3 + i] = (float)(l * 100 + px * 10 + i);
  CHECK(ft_align_rgb_rows(t, 6, 2, 1) == 4);
  for(o = 0; o < 4; o++)
    for(px = 0; px < 2; px++) {
      CHECK_NEAR(t[(o * 2 + px) * 3 + 0], (o + 2) * 100 + px * 10, 1e-9);
      CHECK_NEAR(t[(o * 2 + px) * 3 + 1], (o + 1) * 100 + px * 10 + 1, 1e-9);
      CHECK_NEAR(t[(o * 2 + px) * 3 + 2], o * 100 + px * 10 + 2, 1e-9);
    }
  CHECK(ft_align_rgb_rows(t, 6, 2, 0) == 6);
  CHECK(ft_align_rgb_rows(t, 4, 2, 2) == 4);
  CHECK_NEAR(t[0], 200, 1e-9);
}

static void test_faulty_pixels_parse_crlf_line_endings(void) {
  static const char txt[] =
    "Faul Pixs\r\n100\t0\r\n1234\t+999\r\n100\t0\r\n100\t0\r\n"
    "2000\t+999\r\n";
  ft_faulty_pixels faulty;
  CHECK(ft_parse_faulty_pixels(txt, sizeof txt - 1, &faulty) == 2);
  CHECK(faulty.count_per_channel[0] == 1 && faulty.ccd_pixels[0][0] == 1234);
  CHECK(faulty.count_per_channel[2] == 1 && faulty.ccd_pixels[2][0] == 2000);
}

static void test_split_of_0_lines_fails(void) {
  ft_err e;
  CHECK(ft_split_calibration(cal, 0, PX, dark, white, &e) == -1);
}

int main(void) {
  test_split_of_a_3150_ppi_calibration();
  test_half_lit_transition_line_is_neither_dark_nor_white();
  test_a_line_lit_by_50_dn_in_blocks_leaves_the_dark_reference();
  test_a_lamp_fading_out_leaves_the_dark_reference();
  test_noisy_slowly_drifting_dark_lines_are_all_kept();
  test_split_of_a_flat_calibration_fails();
  test_split_needs_10_dark_and_10_white_lines();
  test_flat_field_is_raw_less_dark_over_span_clipped_to_0_1();
  test_flat_field_span_below_1_dn_counts_as_1_dn();
  test_faulty_pixels_parse_per_channel_after_each_100_0_marker();
  test_faulty_pixels_past_64_per_channel_are_dropped();
  test_faulty_pixels_interpolate_from_good_neighbours();
  test_align_takes_red_2k_and_green_k_lines_ahead_of_blue();
  test_faulty_pixel_left_of_the_window_is_ignored();
  test_faulty_ccd_pixel_at_bin_4_repairs_its_column_on_every_line();
  test_repair_refuses_bin_0();
  test_faulty_edge_pixel_copies_its_one_neighbour();
  test_all_faulty_line_stays_as_it_is();
  test_align_6_lines_of_2_pixels();
  test_faulty_pixels_parse_crlf_line_endings();
  test_split_of_0_lines_fails();
  return TEST_DONE();
}
