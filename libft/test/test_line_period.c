/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>

#include "ft_geom.h"
#include "ft_line_period.h"
#include "ft_plan.h"
#include "test/ftest.h"

#define PREVIEW_PIXELS 666
#define CROP_2000_PIXELS 630
#define WIDEST_PIXELS 3780
#define LOW_PPI 2000
#define MID_PPI 4000
#define PREVIEW_BIN 12
#define DMAX_BIN 1
#define FAST_BIN_AT_1730_PPI 3
#define DMAX_1730_PPI_PIXELS 2179
#define DMAX_1500_PPI_PIXELS 1889
#define DMAX_3461_PPI_WHOLE_HOLDER_PIXELS 7783
#define EVERY_CCD_PIXEL FT_CCD_PIXELS_READ
#define DMAX_1730_PPI 1731

static ft_line_period_setting at_bin(uint32_t bin, uint32_t pixels_per_line) {
  ft_line_period_setting setting = {bin, pixels_per_line};
  return setting;
}

static ft_line_period_setting preview(uint32_t pixels_per_line) {
  return at_bin(PREVIEW_BIN, pixels_per_line);
}

static bool is_drum_within_reach(uint32_t window_ppi, uint32_t exposure_x100,
                                 uint32_t pixels_per_line) {
  uint8_t byte = FT_LINE_PERIOD_BYTE_STOCK;
  if(ft_find_line_period_byte_for_exposure(
       exposure_x100, preview(pixels_per_line), &byte) != 0)
    return false;
  uint32_t stretch =
    ft_get_line_period_stretch_x10000(byte, preview(pixels_per_line));
  return ft_is_drum_resolution_field_within_reach(ft_get_stretched_drum_field(
    window_ppi * FT_RESOLUTION_FIELD_PER_PPI, stretch));
}

static bool is_within(uint32_t got, uint32_t want, uint32_t tolerance) {
  return got + tolerance >= want && got <= want + tolerance;
}

static void test_stock_byte_does_not_stretch(void) {
  CHECK(ft_get_line_period_stretch_x10000(0, preview(PREVIEW_PIXELS)) == 10000);
  CHECK(ft_get_line_period_stretch_x10000(2, preview(PREVIEW_PIXELS)) == 10000);
}

static void test_stretch_grows_with_byte_as_measured(void) {
  CHECK(is_within(
    ft_get_line_period_stretch_x10000(64, preview(PREVIEW_PIXELS)), 13057, 30));
  CHECK(
    is_within(ft_get_line_period_stretch_x10000(128, preview(PREVIEW_PIXELS)),
              16250, 30));
  CHECK(
    is_within(ft_get_line_period_stretch_x10000(255, preview(PREVIEW_PIXELS)),
              22463, 70));
  CHECK(
    is_within(ft_get_line_period_stretch_x10000(7, preview(CROP_2000_PIXELS)),
              10240, 10));
}

static void test_bound_is_never_below_the_stretch(void) {
  const uint32_t widths[] = {1, PREVIEW_PIXELS, WIDEST_PIXELS};
  for(uint32_t index = 0; index < sizeof widths / sizeof widths[0]; index++) {
    for(uint32_t byte = 0; byte <= 255; byte++) {
      CHECK(ft_get_line_period_stretch_bound_x10000((uint8_t)byte,
                                                    preview(widths[index])) >=
            ft_get_line_period_stretch_x10000((uint8_t)byte,
                                              preview(widths[index])));
    }
  }
}

static void test_byte_for_exposure(void) {
  uint8_t byte = 0;
  CHECK(ft_find_line_period_byte_for_exposure(0, preview(PREVIEW_PIXELS),
                                              &byte) == 0);
  CHECK(byte == FT_LINE_PERIOD_BYTE_STOCK);
  byte = 0;
  CHECK(ft_find_line_period_byte_for_exposure(100, preview(PREVIEW_PIXELS),
                                              &byte) == 0);
  CHECK(byte == FT_LINE_PERIOD_BYTE_STOCK);
  CHECK(ft_find_line_period_byte_for_exposure(225, preview(PREVIEW_PIXELS),
                                              &byte) == 0);
  CHECK(
    is_within(ft_get_line_period_stretch_x10000(byte, preview(PREVIEW_PIXELS)),
              22500, 70));
  CHECK(ft_find_line_period_byte_for_exposure(226, preview(PREVIEW_PIXELS),
                                              &byte) == -1);
  CHECK(ft_find_line_period_byte_for_exposure(225, preview(100), &byte) == -1);
}

static void test_drum_reach_is_the_largest_exposure_within_reach(void) {
  const uint32_t widths[] = {PREVIEW_PIXELS, WIDEST_PIXELS};
  for(uint32_t index = 0; index < sizeof widths / sizeof widths[0]; index++) {
    uint32_t pixels = widths[index];
    CHECK(ft_find_exposure_reach_x100(LOW_PPI, preview(pixels)) ==
          FT_EXPOSURE_MAX_MEASURED_LINEAR_X100);
    uint32_t reach = ft_find_exposure_reach_x100(MID_PPI, preview(pixels));
    CHECK(reach > FT_EXPOSURE_STOCK_X100);
    CHECK(reach < FT_EXPOSURE_MAX_MEASURED_LINEAR_X100);
    CHECK(is_drum_within_reach(MID_PPI, reach, pixels));
    CHECK(is_drum_within_reach(MID_PPI, reach + 1, pixels) == false);
    uint32_t at_most =
      ft_find_exposure_reach_x100(FT_FIRMWARE_PPI_MAX, preview(pixels));
    uint8_t byte = 0;
    CHECK(ft_find_line_period_byte_for_exposure(at_most, preview(pixels),
                                                &byte) == 0);
    CHECK(byte == FT_LINE_PERIOD_BYTE_STOCK);
  }
}

static void test_dmax_stretch_is_the_measured_line_time_ratio(void) {
  ft_line_period_setting dmax = at_bin(DMAX_BIN, DMAX_1730_PPI_PIXELS);
  CHECK(is_within(ft_get_line_period_stretch_x10000(63, dmax), 12956, 40));
  CHECK(is_within(ft_get_line_period_stretch_x10000(81, dmax), 13866, 80));
  CHECK(is_within(ft_get_line_period_stretch_x10000(
                    93, at_bin(DMAX_BIN, DMAX_1500_PPI_PIXELS)),
                  14384, 80));
}

static void test_dmax_reaches_x2_22_at_the_last_byte(void) {
  ft_line_period_setting dmax = at_bin(DMAX_BIN, DMAX_1730_PPI_PIXELS);
  uint8_t byte = 0;
  CHECK(ft_find_line_period_byte_for_exposure(222, dmax, &byte) == 0);
  CHECK(byte >= 250);
  CHECK(ft_find_line_period_byte_for_exposure(225, dmax, &byte) == -1);
  CHECK(ft_find_exposure_reach_x100(DMAX_1730_PPI, dmax) == 222);
  CHECK(ft_find_line_period_byte_for_exposure(180, dmax, &byte) == 0);
  CHECK(is_within(ft_get_line_period_stretch_x10000(byte, dmax), 18000, 30));
}

static void test_settings_never_measured_get_no_byte(void) {
  const ft_line_period_setting never[] = {
    at_bin(FAST_BIN_AT_1730_PPI, DMAX_1730_PPI_PIXELS),
    at_bin(DMAX_BIN, EVERY_CCD_PIXEL + 1),
    at_bin(DMAX_BIN, DMAX_1500_PPI_PIXELS - 1)};
  for(uint32_t index = 0; index < sizeof never / sizeof never[0]; index++) {
    uint8_t byte = 0;
    CHECK(ft_is_line_period_measured(never[index]) == false);
    CHECK(ft_find_line_period_byte_for_exposure(150, never[index], &byte) ==
          -1);
    CHECK(ft_find_line_period_byte_for_exposure(100, never[index], &byte) == 0);
    CHECK(ft_find_exposure_reach_x100(DMAX_1730_PPI, never[index]) ==
          FT_EXPOSURE_STOCK_X100);
  }
}

static void test_dmax_is_measured_up_to_every_ccd_pixel(void) {
  const uint32_t widths[] = {
    DMAX_1500_PPI_PIXELS, DMAX_3461_PPI_WHOLE_HOLDER_PIXELS, EVERY_CCD_PIXEL};
  CHECK(EVERY_CCD_PIXEL == 7992);
  for(uint32_t index = 0; index < sizeof widths / sizeof widths[0]; index++) {
    ft_line_period_setting dmax = at_bin(DMAX_BIN, widths[index]);
    uint8_t byte = 0;
    CHECK(ft_is_line_period_measured(dmax));
    CHECK(ft_find_line_period_byte_for_exposure(170, dmax, &byte) == 0);
    CHECK(is_within(ft_get_line_period_stretch_x10000(byte, dmax), 17000, 30));
  }
}

static void test_dmax_bound_is_the_measured_stretch(void) {
  const uint32_t widths[] = {DMAX_1500_PPI_PIXELS, DMAX_1730_PPI_PIXELS,
                             EVERY_CCD_PIXEL};
  for(uint32_t index = 0; index < sizeof widths / sizeof widths[0]; index++) {
    ft_line_period_setting dmax = at_bin(DMAX_BIN, widths[index]);
    for(uint32_t byte = 0; byte <= 255; byte++) {
      CHECK(ft_get_line_period_stretch_bound_x10000((uint8_t)byte, dmax) ==
            ft_get_line_period_stretch_x10000((uint8_t)byte, dmax));
    }
  }
}

static void test_other_settings_keep_the_margin_and_the_floor(void) {
  const struct {
    ft_line_period_setting setting;
    uint8_t byte;
    uint32_t bound_x10000;
  } kept[] = {
    {{PREVIEW_BIN, 1}, 3, 10051},
    {{PREVIEW_BIN, 1}, 255, 22903},
    {{PREVIEW_BIN, PREVIEW_PIXELS}, 64, 13522},
    {{PREVIEW_BIN, PREVIEW_PIXELS}, 255, 24371},
    {{PREVIEW_BIN, WIDEST_PIXELS}, 255, 87451},
    {{FAST_BIN_AT_1730_PPI, DMAX_1730_PPI_PIXELS}, 128, 32828},
    {{DMAX_BIN, DMAX_1500_PPI_PIXELS - 1}, 128, 29875},
    {{DMAX_BIN, EVERY_CCD_PIXEL + 1}, 128, 86353},
  };
  for(uint32_t index = 0; index < sizeof kept / sizeof kept[0]; index++) {
    CHECK(ft_get_line_period_stretch_bound_x10000(
            kept[index].byte, kept[index].setting) == kept[index].bound_x10000);
  }
}

static void test_drum_field_is_refused_past_the_firmware_ppi(void) {
  uint32_t most = FT_FIRMWARE_PPI_MAX * FT_RESOLUTION_FIELD_PER_PPI;
  CHECK(ft_is_drum_resolution_field_within_reach(most));
  CHECK(ft_is_drum_resolution_field_within_reach(most + 1) == false);
  CHECK(ft_get_stretched_drum_field(MID_PPI * FT_RESOLUTION_FIELD_PER_PPI,
                                    FT_LINE_PERIOD_STRETCH_ONE_X10000) ==
        MID_PPI * FT_RESOLUTION_FIELD_PER_PPI);
  CHECK(ft_get_stretched_drum_field(3, 15000) == 5);
}

int main(void) {
  test_stock_byte_does_not_stretch();
  test_stretch_grows_with_byte_as_measured();
  test_bound_is_never_below_the_stretch();
  test_byte_for_exposure();
  test_drum_reach_is_the_largest_exposure_within_reach();
  test_dmax_stretch_is_the_measured_line_time_ratio();
  test_dmax_reaches_x2_22_at_the_last_byte();
  test_settings_never_measured_get_no_byte();
  test_dmax_is_measured_up_to_every_ccd_pixel();
  test_dmax_bound_is_the_measured_stretch();
  test_other_settings_keep_the_margin_and_the_floor();
  test_drum_field_is_refused_past_the_firmware_ppi();
  return TEST_DONE();
}
