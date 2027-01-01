/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_geom.h"
#include "ft_holder.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define CENTRE_CCD_PIXEL \
  (FT_CCD_PIXEL_AT_WINDOW_X_0 + FT_DEFAULT_CCD_CENTRE_PIXEL)
#define CENTRE_STORED_IN_THE_MEASURED_SCANNER 3995

static void test_mm_map_straight_onto_ccd_pixels_from_144_at_scale_6000(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(10.0, 6000, FT_DEFAULT_CCD_CENTRE_PIXEL),
             10.0 / 25.4 * 6000 + 144, 1e-9);
}

static void test_the_ccd_centre_is_the_fixed_point_of_every_scale(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(
               ft_get_across_mm_from_ccd_pixel(CENTRE_CCD_PIXEL, 6000,
                                               FT_DEFAULT_CCD_CENTRE_PIXEL),
               3800, FT_DEFAULT_CCD_CENTRE_PIXEL),
             CENTRE_CCD_PIXEL, 1e-9);
  CHECK_NEAR(
    ft_get_across_mm_from_ccd_pixel(
      ft_get_ccd_pixel_from_mm(13.0, 4800, FT_DEFAULT_CCD_CENTRE_PIXEL), 4800,
      FT_DEFAULT_CCD_CENTRE_PIXEL),
    13.0, 1e-9);
}

static void test_output_pixels_sum_bin_ccd_pixels_from_144(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_output(98, 0, 6), 732, 1e-9);
  CHECK_NEAR(ft_get_ccd_pixel_from_output(2, 3, 12), 204, 1e-9);
  CHECK_NEAR(ft_get_ccd_pixel_from_output(5, 0, 1), 149, 1e-9);
  CHECK_NEAR(
    ft_get_across_mm_from_ccd_pixel(144, 6000, FT_DEFAULT_CCD_CENTRE_PIXEL), 0,
    1e-9);
}

static void test_output_pixels_from_mm_round_half_up_at_the_ppi(void) {
  CHECK(ft_get_output_pixels_from_mm(5, 1000) == 197);
  CHECK(ft_get_output_pixels_from_mm(0.012, 1000) == 0);
  CHECK(ft_get_output_pixels_from_mm(0.0127, 1000) == 1);
  CHECK(ft_get_output_pixels_from_mm(0.0381, 1000) == 2);
  CHECK(ft_get_output_pixels_from_mm(1.27, 2000) == 100);
  CHECK(ft_get_output_pixels_from_mm(32, 6300) == 7937);
  CHECK(ft_get_output_pixels_from_mm(231, 525) == 4775);
}

static void test_the_stored_centre_puts_the_measured_edges_in_place(void) {
  static const double ACROSS_MM_AT_2000[5] = {28.663, 1.276, 2.499, 27.456,
                                              28.681};
  static const double CCD_PIXEL_AT_2000[5] = {5061.3, 2913.3, 3009.7, 4967.4,
                                              5063.3};
  static const double ACROSS_MM_AT_1500[5] = {28.637, 1.248, 2.481, 27.431,
                                              28.663};
  static const double CCD_PIXEL_AT_1500[5] = {4822.9, 3214.4, 3287.1, 4752.3,
                                              4824.1};
  for(int i = 0; i < 5; i++) {
    CHECK_NEAR(
      ft_get_across_mm_from_ccd_pixel(CCD_PIXEL_AT_2000[i], 2000,
                                      CENTRE_STORED_IN_THE_MEASURED_SCANNER),
      ACROSS_MM_AT_2000[i], 0.02);
    CHECK_NEAR(
      ft_get_across_mm_from_ccd_pixel(CCD_PIXEL_AT_1500[i], 1500,
                                      CENTRE_STORED_IN_THE_MEASURED_SCANNER),
      ACROSS_MM_AT_1500[i], 0.09);
  }
}

static void test_only_a_stored_centre_near_the_default_is_used(void) {
  CHECK(ft_get_usable_ccd_centre_pixel(3995) == 3995);
  CHECK(ft_get_usable_ccd_centre_pixel(3900) == 3900);
  CHECK(ft_get_usable_ccd_centre_pixel(4100) == 4100);
  CHECK(ft_get_usable_ccd_centre_pixel(3899) == 4000);
  CHECK(ft_get_usable_ccd_centre_pixel(4101) == 4000);
  CHECK(ft_get_usable_ccd_centre_pixel(0) == 4000);
  CHECK(ft_get_usable_ccd_centre_pixel(INT32_MIN) == 4000);
}

static void test_scale_correction_is_held_flat_below_1500(void) {
  double scale_ppi = 1200 * (1491.5 / 1500.0);
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(5.0, 1200, 3950),
             144 + 3950 + (5.0 / 25.4 * 6000 - 3950) * scale_ppi / 6000, 1e-9);
}

static void test_scale_is_uncorrected_at_3150_and_above(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(5.0, 3150, 3950),
             144 + 3950 + (5.0 / 25.4 * 6000 - 3950) * 3150 / 6000, 1e-9);
}

static void test_correction_is_continuous_at_2000_and_3150(void) {
  CHECK_NEAR(
    ft_get_across_mm_from_ccd_pixel(3000, 3149.999,
                                    FT_DEFAULT_CCD_CENTRE_PIXEL),
    ft_get_across_mm_from_ccd_pixel(3000, 3150, FT_DEFAULT_CCD_CENTRE_PIXEL),
    1e-4);
  CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(3000, 1999.999,
                                             FT_DEFAULT_CCD_CENTRE_PIXEL),
             ft_get_across_mm_from_ccd_pixel(3000, 2000.001,
                                             FT_DEFAULT_CCD_CENTRE_PIXEL),
             1e-4);
}

static void test_unknown_holders_are_null(void) {
  CHECK(ft_find_holder("60x180") == NULL);
  CHECK(ft_find_holder(NULL) == NULL);
}

static void test_holder_list_ends_with_null(void) {
  CHECK(strcmp(ft_get_holder_id_at(0), "24x217") == 0);
  CHECK(strcmp(ft_get_holder_id_at(1), "3x6x6") == 0);
  CHECK(ft_get_holder_id_at(2) == NULL);
}

static void test_index_from_mm_is_clamped_to_minus_1_and_last_plus_1(void) {
  CHECK(ft_get_index_from_mm(12.0, 0.0, 0.1, 400) == 120);
  CHECK(ft_get_index_from_mm(-5.0, 0.0, 0.1, 400) == -1);
  CHECK(ft_get_index_from_mm(99.0, 0.0, 0.1, 400) == 401);
  CHECK(ft_get_index_from_mm(NAN, 0.0, 0.1, 400) == -1);
  CHECK(ft_get_index_from_mm(40.0, 0.0, 0.1, 400) == 400);
  CHECK(ft_get_index_from_mm(0.05, 0.0, 0.1, 400) == 1);
}

static void test_ccd_reach_across_at_3150_bin_1(void) {
  double lo, hi;
  ft_get_ccd_reach_mm(3150, 1, FT_DEFAULT_CCD_CENTRE_PIXEL, &lo, &hi);
  CHECK_NEAR(lo, -15.32063, 1e-4);
  CHECK_NEAR(hi, 49.12279, 1e-4);
}

static void test_crop_window_along_limit_is_the_232_mm_drum(void) {
  CHECK(FT_DRUM_TRAVEL_MM == 232.0);
}

static void test_window_pixels_from_um_count_in_integers(void) {
  CHECK(ft_get_window_pixels_from_um(8636, 525) == 179);
  CHECK(ft_get_window_pixels_from_um(2300, 635) == 58);
  CHECK(ft_get_window_pixels_from_um(12699, 1) == 0);
  CHECK(ft_get_window_pixels_from_um(12700, 1) == 1);
  CHECK(ft_get_window_pixels_from_um(31980, 4000) == 5036);
  for(int64_t ppi = 525; ppi <= 6300; ppi += 25) {
    for(int64_t um = 1000; um <= 32000; um += 7) {
      int64_t pixels = ft_get_window_pixels_from_um(um, ppi);
      CHECK(pixels * 25400 * 2 <= 2 * um * ppi + 25400);
      CHECK((pixels + 1) * 25400 * 2 > 2 * um * ppi + 25400);
    }
  }
}

int main(void) {
  load_repo_holders();
  test_output_pixels_from_mm_round_half_up_at_the_ppi();
  test_window_pixels_from_um_count_in_integers();
  test_mm_map_straight_onto_ccd_pixels_from_144_at_scale_6000();
  test_the_ccd_centre_is_the_fixed_point_of_every_scale();
  test_output_pixels_sum_bin_ccd_pixels_from_144();
  test_the_stored_centre_puts_the_measured_edges_in_place();
  test_only_a_stored_centre_near_the_default_is_used();
  test_scale_correction_is_held_flat_below_1500();
  test_scale_is_uncorrected_at_3150_and_above();
  test_correction_is_continuous_at_2000_and_3150();
  test_unknown_holders_are_null();
  test_holder_list_ends_with_null();
  test_index_from_mm_is_clamped_to_minus_1_and_last_plus_1();
  test_ccd_reach_across_at_3150_bin_1();
  test_crop_window_along_limit_is_the_232_mm_drum();
  return TEST_DONE();
}
