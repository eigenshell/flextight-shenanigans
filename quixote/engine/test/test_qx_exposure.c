/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "ft_line_period.h"
#include "ft_plan.h"
#include "qx_exposure.h"
#include "test/ftest.h"

#define MM_PER_INCH 25.4
#define MEASURED_WINDOW_PIXELS 2000
#define NARROWEST_MEASURED_WINDOW_PIXELS FT_LINE_PERIOD_BIN_1_PIXELS_MIN
#define DMAX_BIN 1
#define DMAX false
#define FAST true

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

int main(void) {
  test_a_dmax_window_gets_the_exposure_of_its_ppi();
  test_the_drum_reaches_every_exposure_and_no_more();
  test_fast_is_never_slowed_also_not_at_bin_1();
  test_a_setting_never_measured_is_not_slowed();
  return TEST_DONE();
}
