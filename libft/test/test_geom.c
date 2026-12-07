/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_geom.h"
#include "ft_holder.h"
#include "test/ftest.h"

static void test_mm_map_straight_onto_ccd_pixels_from_144_at_scale_6000(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(10.0, 6000), 10.0 / 25.4 * 6000 + 144,
             1e-9);
}

static void test_optical_axis_is_the_fixed_point_of_every_scale(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(
               ft_get_across_mm_from_ccd_pixel(FT_CCD_AXIS_PIXEL, 6000), 3800),
             FT_CCD_AXIS_PIXEL, 1e-9);
  CHECK_NEAR(
    ft_get_across_mm_from_ccd_pixel(ft_get_ccd_pixel_from_mm(13.0, 4800), 4800),
    13.0, 1e-9);
}

static void test_hardware_crop_at_13_mm_and_2400_ppi_bin_2_starts_at_1626(
  void) {
  CHECK_NEAR(
    (ft_get_ccd_pixel_from_mm(13.0, 4800) - FT_CCD_PIXEL_AT_WINDOW_X_0) / 2,
    1626, 0.6);
}

static void test_output_pixels_sum_bin_ccd_pixels_from_144(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_output(98, 0, 6), 732, 1e-9);
  CHECK_NEAR(ft_get_ccd_pixel_from_output(2, 3, 12), 204, 1e-9);
  CHECK_NEAR(ft_get_ccd_pixel_from_output(5, 0, 1), 149, 1e-9);
  CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(144, 6000), 0, 1e-9);
  CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(4118, 6000), 16.8233, 1e-4);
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

static void test_correction_below_3150_matches_the_measured_edges(void) {
  const double hc[5] = {5061.3, 2913.3, 3009.7, 4967.4, 5063.3};
  const double hm[5] = {28.663, 1.276, 2.499, 27.456, 28.681};
  const double nc[5] = {4822.9, 3214.4, 3287.1, 4752.3, 4824.1};
  const double nm[5] = {28.637, 1.248, 2.481, 27.431, 28.663};
  int i;
  for(i = 0; i < 5; i++) {
    CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(hc[i], 2000), hm[i], 0.01);
    CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(nc[i], 1500), nm[i], 0.01);
    CHECK_NEAR(ft_get_ccd_pixel_from_mm(
                 ft_get_across_mm_from_ccd_pixel(hc[i], 2000), 2000),
               hc[i], 1e-6);
  }
}

static void test_optics_correction_is_held_flat_below_1500(void) {
  double scale_ppi = 1200 * (1491.5 / 1500.0);
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(5.0, 1200),
             4132.9 + (5.0 / 25.4 * 6000 + 144 - 4132.9) * scale_ppi / 6000,
             1e-9);
}

static void test_model_is_unchanged_at_3150_and_above(void) {
  CHECK_NEAR(ft_get_ccd_pixel_from_mm(5.0, 3150),
             4118 + (5.0 / 25.4 * 6000 + 144 - 4118) * 3150 / 6000, 1e-9);
  CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(2000, 6300),
             ((2000 - 4118) * 6000 / 6300.0 + 4118 - 144) * 25.4 / 6000, 1e-9);
}

static void test_correction_is_continuous_at_2000_and_3150(void) {
  CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(3000, 3149.999),
             ft_get_across_mm_from_ccd_pixel(3000, 3150), 1e-4);
  CHECK_NEAR(ft_get_across_mm_from_ccd_pixel(3000, 1999.999),
             ft_get_across_mm_from_ccd_pixel(3000, 2000.001), 1e-4);
}

static void test_holder_24x217_grid_is_flexcolor_3f_autoframe_at_630_ppi(void) {
  const ft_holder* h = ft_find_holder("24x217");
  CHECK(h != NULL);
  CHECK_NEAR(h->crop_along_max_mm, 231.0, 1e-9);
  CHECK_NEAR(h->crop_across_max_mm, 32.0, 1e-9);
  CHECK(h->fallback_grid_frame_count == 6);
  CHECK(strcmp(h->type_id, "24x217") == 0);
  CHECK_NEAR(h->fallback_grid_first_frame_mm, 50 / 630.0 * 25.4, 0.01);
  CHECK_NEAR(h->fallback_grid_pitch_mm, 943 / 630.0 * 25.4, 0.01);
  CHECK_NEAR(h->fallback_grid_frame_length_mm, 992 / 630.0 * 25.4, 0.01);
}

static void test_last_grid_frame_overshoots_the_scan_length(void) {
  const ft_holder* h = ft_find_holder("24x217");
  CHECK_NEAR(h->fallback_grid_first_frame_mm +
               (h->fallback_grid_frame_count - 1) * h->fallback_grid_pitch_mm +
               h->fallback_grid_frame_length_mm,
             232.12, 1e-9);
  CHECK(h->fallback_grid_first_frame_mm +
          (h->fallback_grid_frame_count - 1) * h->fallback_grid_pitch_mm +
          h->fallback_grid_frame_length_mm >
        h->crop_along_max_mm);
}

static void test_unknown_holders_are_null(void) {
  CHECK(ft_find_holder("60x180") == NULL);
  CHECK(ft_find_holder(NULL) == NULL);
}

static void test_holder_list_ends_with_null(void) {
  CHECK(ft_get_holder_at(0) != NULL);
  CHECK(ft_get_holder_at(1) == NULL);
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
  ft_get_ccd_reach_mm(3150, 1, &lo, &hi);
  CHECK_NEAR(lo, -15.22105, 1e-4);
  CHECK_NEAR(hi, 49.22238, 1e-4);
}

static void test_crop_window_limits_are_32_by_231_mm(void) {
  CHECK(FT_CROP_ACROSS_MAX_MM == 32.0 && FT_CROP_ALONG_MAX_MM == 231.0);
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
  test_output_pixels_from_mm_round_half_up_at_the_ppi();
  test_window_pixels_from_um_count_in_integers();
  test_mm_map_straight_onto_ccd_pixels_from_144_at_scale_6000();
  test_optical_axis_is_the_fixed_point_of_every_scale();
  test_hardware_crop_at_13_mm_and_2400_ppi_bin_2_starts_at_1626();
  test_output_pixels_sum_bin_ccd_pixels_from_144();
  test_correction_below_3150_matches_the_measured_edges();
  test_optics_correction_is_held_flat_below_1500();
  test_model_is_unchanged_at_3150_and_above();
  test_correction_is_continuous_at_2000_and_3150();
  test_holder_24x217_grid_is_flexcolor_3f_autoframe_at_630_ppi();
  test_last_grid_frame_overshoots_the_scan_length();
  test_unknown_holders_are_null();
  test_holder_list_ends_with_null();
  test_index_from_mm_is_clamped_to_minus_1_and_last_plus_1();
  test_ccd_reach_across_at_3150_bin_1();
  test_crop_window_limits_are_32_by_231_mm();
  return TEST_DONE();
}
