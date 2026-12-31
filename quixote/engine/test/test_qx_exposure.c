/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "ft_line_period.h"
#include "ft_plan.h"
#include "ft_white_check.h"
#include "qx_exposure.h"
#include "test/ftest.h"

#define MM_PER_INCH 25.4
#define MEASURED_WINDOW_PIXELS 2000
#define NARROWEST_MEASURED_WINDOW_PIXELS FT_LINE_PERIOD_BIN_1_PIXELS_MIN
#define DMAX_BIN 1
#define DMAX false
#define FAST true
#define DARK_DN 280
#define BRIGHTEST_RED_DN_AT_3460_AND_1X 9344
#define SENSOR_STOPS_NEAR_DN 15960
#define FRAMES 3

static ft_crop_request window_of(double ppi, int bin, uint32_t pixels) {
  ft_crop_request request;
  memset(&request, 0, sizeof request);
  request.ppi = ppi;
  request.bin_or_0_fastest = bin;
  request.w_mm = pixels * MM_PER_INCH / ppi;
  CHECK(qx_get_window_pixels_per_line(&request) == pixels);
  return request;
}

static uint32_t get_dmax_exposure_x100(double ppi) {
  ft_crop_request window = window_of(ppi, DMAX_BIN, MEASURED_WINDOW_PIXELS);
  return qx_get_window_exposure_x100(&window, DMAX);
}

static void test_a_dmax_window_gets_the_exposure_of_its_ppi(void) {
  static const struct {
    double ppi;
    uint32_t exposure_x100;
  } EXPECTED[] = {{1220, 100}, {1730, 100}, {2000, 100}, {2449, 100},
                  {2450, 120}, {2999, 120}, {3000, 145}, {3459, 145},
                  {3460, 170}, {4000, 157}, {4800, 131}, {6300, 100}};
  for(size_t index = 0; index < sizeof EXPECTED / sizeof EXPECTED[0]; index++)
    CHECK(get_dmax_exposure_x100(EXPECTED[index].ppi) ==
          EXPECTED[index].exposure_x100);
}

static bool is_drum_within_reach(uint32_t ppi, uint32_t exposure_x100) {
  ft_line_period_setting setting = {DMAX_BIN, MEASURED_WINDOW_PIXELS};
  uint8_t byte = FT_LINE_PERIOD_BYTE_STOCK;
  if(ft_find_line_period_byte_for_exposure(exposure_x100, setting, &byte) != 0)
    return false;
  uint32_t stretch = ft_get_line_period_stretch_x10000(byte, setting);
  return ft_is_drum_resolution_field_within_reach(
    ft_get_stretched_drum_field(ppi * FT_RESOLUTION_FIELD_PER_PPI, stretch));
}

static void test_the_drum_reaches_every_exposure_and_no_more(void) {
  for(uint32_t ppi = 2450; ppi <= FT_FIRMWARE_PPI_MAX; ppi++) {
    uint32_t exposure = get_dmax_exposure_x100(ppi);
    CHECK(is_drum_within_reach(ppi, exposure));
    if(ppi >= 3460 && exposure < 170)
      CHECK(is_drum_within_reach(ppi, exposure + 1) == false);
  }
}

static void test_fast_is_never_slowed_also_not_at_bin_1(void) {
  ft_crop_request window = window_of(3460, DMAX_BIN, MEASURED_WINDOW_PIXELS);
  CHECK(qx_get_window_exposure_x100(&window, FAST) == FT_EXPOSURE_STOCK_X100);
  CHECK(qx_get_window_exposure_x100(&window, DMAX) > FT_EXPOSURE_STOCK_X100);
}

static void test_a_setting_never_measured_is_not_slowed(void) {
  ft_crop_request narrow =
    window_of(3460, DMAX_BIN, NARROWEST_MEASURED_WINDOW_PIXELS - 1);
  ft_crop_request just_wide_enough =
    window_of(3460, DMAX_BIN, NARROWEST_MEASURED_WINDOW_PIXELS);
  ft_crop_request binned = window_of(2450, 2, MEASURED_WINDOW_PIXELS);
  CHECK(qx_get_window_exposure_x100(&narrow, DMAX) == FT_EXPOSURE_STOCK_X100);
  CHECK(qx_get_window_exposure_x100(&just_wide_enough, DMAX) == 170);
  CHECK(qx_get_window_exposure_x100(&binned, DMAX) == FT_EXPOSURE_STOCK_X100);
}

static ft_dmax_table table_after_a_preview(void) {
  ft_dmax_table table;
  memset(&table, 0, sizeof table);
  ft_dmax_measure saturated = {
    1730, 185, 53, {290, 300, 300}, {15660, 10350, 11730}, {3, 3, 3}, {0}, ""};
  ft_dmax_measure preview = {
    6300, 200, 50, {280, 280, 280}, {4300, 2740, 3130}, {3, 3, 3}, {0}, ""};
  ft_put_dmax_measure(&table, &preview);
  ft_put_dmax_measure(&table, &saturated);
  return table;
}

static uint32_t scan(ft_dmax_table* table, uint32_t ppi, const char* strip,
                     double lamp, bool* is_clipped) {
  static const double SPAN_OVER_RED[] = {1, 2740 / 4300.0, 3130 / 4300.0};
  uint32_t exposure = qx_shorten_until_the_white_fits(
    get_dmax_exposure_x100(ppi), ppi, &ft_lens_default, &table->clipping_white,
    strip);
  qx_slowed_white slowed = {strip, ppi, exposure / 100.0, {0}};
  double light = lamp *
                 ft_estimate_relative_light(&ft_lens_default, ppi) /
                 ft_estimate_relative_light(&ft_lens_default, 3460);
  *is_clipped = false;
  for(int channel = 0; channel < 3; channel++) {
    double dn = (DARK_DN + (BRIGHTEST_RED_DN_AT_3460_AND_1X - DARK_DN) *
                             SPAN_OVER_RED[channel] *
                             light) *
                exposure /
                100;
    if(dn > SENSOR_STOPS_NEAR_DN) dn = SENSOR_STOPS_NEAR_DN;
    if(dn >= FT_WHITE_CLIPPED_FROM_MEAN_DN) *is_clipped = true;
    slowed.brightest_dn[channel] = (uint32_t)dn;
  }
  qx_learn_clipping_white(table, &ft_lens_default, &slowed);
  return exposure;
}

static uint32_t scan_strip(ft_dmax_table* table, uint32_t ppi,
                           const char* strip, double lamp, bool* is_clipped) {
  uint32_t first = scan(table, ppi, strip, lamp, is_clipped);
  for(int frame = 1; frame < FRAMES; frame++)
    CHECK(scan(table, ppi, strip, lamp, is_clipped) == first);
  printf("%s %u%s  ", strip, (unsigned)first, *is_clipped ? " clips" : "");
  return first;
}

static void test_a_bright_lamp_clips_one_strip_and_a_normal_one_ends_it(void) {
  static const double LAMPS[] = {1.02, 1.05, 1.15, 1.30, 1.45};
  static const uint32_t PPIS[] = {2450, 3000, 3460, 4000};
  for(size_t at = 0; at < 4 * sizeof LAMPS / sizeof LAMPS[0]; at++) {
    uint32_t ppi = PPIS[at % 4];
    double lamp = LAMPS[at / 4];
    uint32_t longest = get_dmax_exposure_x100(ppi);
    ft_dmax_table table = table_after_a_preview();
    bool is_clipped;
    printf("%u ppi, lamp x%.2f: ", (unsigned)ppi, lamp);
    CHECK(scan_strip(&table, ppi, "s1", lamp, &is_clipped) == longest);
    bool is_learned = is_clipped;
    uint32_t second = scan_strip(&table, ppi, "s2", lamp, &is_clipped);
    CHECK(is_learned ? second < longest : second == longest);
    CHECK(is_clipped == false || second == 101);
    if(second < longest)
      CHECK(second > 100 && is_drum_within_reach(ppi, second));
    CHECK(scan_strip(&table, ppi, "s3", lamp, &is_clipped) == second);
    scan_strip(&table, ppi, "s4", 0.97, &is_clipped);
    CHECK(scan_strip(&table, ppi, "s5", 0.97, &is_clipped) == longest);
    printf("\n");
  }
}

static void test_a_lamp_that_clips_every_channel_needs_one_strip_more(void) {
  ft_dmax_table table = table_after_a_preview();
  bool is_clipped;
  uint32_t first = scan_strip(&table, 3460, "s1", 1.9, &is_clipped);
  uint32_t second = scan_strip(&table, 3460, "s2", 1.9, &is_clipped);
  uint32_t third = scan_strip(&table, 3460, "s3", 1.9, &is_clipped);
  CHECK(first == 170 && second < first);
  CHECK(third <= second && third > 100);
  CHECK(is_clipped == false || third == 101);
  scan_strip(&table, 3460, "s4", 0.97, &is_clipped);
  CHECK(scan_strip(&table, 3460, "s5", 0.97, &is_clipped) == 170);
  printf("\n");
}

static void test_a_lamp_that_never_clips_leaves_the_table_as_it_was(void) {
  ft_dmax_table table = table_after_a_preview();
  ft_dmax_table before = table;
  bool is_clipped;
  CHECK(scan_strip(&table, 3460, "s1", 1, &is_clipped) == 170);
  CHECK(memcmp(&table, &before, sizeof table) == 0);
  printf("\n");
}

static void test_the_same_white_again_changes_nothing(void) {
  ft_dmax_table table = table_after_a_preview();
  bool is_clipped;
  scan_strip(&table, 3460, "s1", 1.1, &is_clipped);
  ft_dmax_table learned = table;
  scan_strip(&table, 3460, "s1", 1.1, &is_clipped);
  scan_strip(&table, 3460, "s2", 1.1, &is_clipped);
  scan_strip(&table, 3460, "s2", 1.09, &is_clipped);
  CHECK(memcmp(&table, &learned, sizeof table) == 0);
  printf("\n");
}

static void test_a_strip_keeps_its_exposure_when_it_clips_again(void) {
  ft_dmax_table table = table_after_a_preview();
  bool is_clipped;
  scan_strip(&table, 3460, "s1", 1.1, &is_clipped);
  uint32_t second = scan_strip(&table, 3460, "s2", 1.25, &is_clipped);
  CHECK(is_clipped && second < 170);
  CHECK(scan_strip(&table, 3460, "s3", 1.25, &is_clipped) < second);
  CHECK(is_clipped == false);
  printf("\n");
}

static void test_long_strip_names_are_told_apart_by_their_end(void) {
  static const char first_strip[] =
    "2025 Brazil, São Paulo and the coast, Fuji 200 pushed one stop, "
    "roll 1.preview1";
  static const char second_strip[] =
    "2025 Brazil, São Paulo and the coast, Fuji 200 pushed one stop, "
    "roll 1.preview2";
  ft_dmax_table table = table_after_a_preview();
  bool is_clipped;
  uint32_t first = scan_strip(&table, 3460, first_strip, 1.1, &is_clipped);
  CHECK(scan_strip(&table, 3460, second_strip, 1.1, &is_clipped) < first);
}

int main(void) {
  test_a_dmax_window_gets_the_exposure_of_its_ppi();
  test_the_drum_reaches_every_exposure_and_no_more();
  test_fast_is_never_slowed_also_not_at_bin_1();
  test_a_setting_never_measured_is_not_slowed();
  test_a_bright_lamp_clips_one_strip_and_a_normal_one_ends_it();
  test_a_lamp_that_clips_every_channel_needs_one_strip_more();
  test_a_lamp_that_never_clips_leaves_the_table_as_it_was();
  test_the_same_white_again_changes_nothing();
  test_a_strip_keeps_its_exposure_when_it_clips_again();
  test_long_strip_names_are_told_apart_by_their_end();
  return TEST_DONE();
}
