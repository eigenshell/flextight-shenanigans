/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_holder.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define CENTRE_OF_12_CCD_PIXELS 5.5

static double standard_window_start_mm(void) {
  return ft_get_across_mm_from_ccd_pixel(
    ft_get_ccd_pixel_from_output(FT_PREVIEW_FIRST_PIXEL, 0, 12), 6300,
    FT_DEFAULT_CCD_CENTRE_PIXEL);
}

static void test_o3150_preview_is_525_ppi_at_bin_6_for_3150_scans(void) {
  const ft_preview* o = ft_find_preview("o3150");
  CHECK(o != NULL &&
        o->ppi_along_and_across == 525.0 &&
        o->bin == 6 &&
        o->detection_box_factor == 1);
  CHECK(o->ppi_along_and_across * o->bin == 3150.0);
  CHECK(ft_get_preview_rgb_row_offset_lines(o) == 2);
}

static void test_find_preview_by_name_and_525_alias(void) {
  const ft_preview* s = ft_find_preview("standard");
  const ft_preview* h = ft_find_preview("1000");
  const ft_preview* n = ft_find_preview("1500");
  CHECK(s && h && n);
  CHECK(ft_find_preview("525") == s);
  CHECK(!ft_find_preview("preview") &&
        !ft_find_preview("hires") &&
        !ft_find_preview(NULL));
  CHECK(s->ppi_along_and_across == 525 &&
        s->bin == 12 &&
        s->detection_box_factor == 1);
  CHECK(h->ppi_along_and_across == 1000 &&
        h->bin == 6 &&
        h->detection_box_factor == 2);
  CHECK(n->ppi_along_and_across == 1500 &&
        n->bin == 4 &&
        n->detection_box_factor == 3);
}

static void test_synthesized_previews_use_the_6000_crop_optics(void) {
  const ft_preview* h = ft_find_preview("1000");
  const ft_preview* n = ft_find_preview("1500");
  CHECK(h->ppi_along_and_across * h->bin == 6000 &&
        n->ppi_along_and_across * n->bin == 6000);
}

static void test_rgb_row_offset_divides_by_the_detection_box(void) {
  const ft_preview* s = ft_find_preview("standard");
  const ft_preview* h = ft_find_preview("1000");
  const ft_preview* n = ft_find_preview("1500");
  CHECK(ft_get_preview_rgb_row_offset_lines(s) == 1 &&
        ft_get_preview_rgb_row_offset_lines(h) == 2 &&
        ft_get_preview_rgb_row_offset_lines(n) == 3);
  CHECK(ft_get_preview_rgb_row_offset_lines(h) % h->detection_box_factor == 0);
  CHECK(ft_get_preview_rgb_row_offset_lines(n) % n->detection_box_factor == 0);
}

static void test_standard_axes_centre_12_ccd_pixels_per_output_pixel(void) {
  ft_axes ax;
  ft_get_preview_axes(ft_find_preview("standard"), NULL, 2,
                      FT_DEFAULT_CCD_CENTRE_PIXEL, &ax);
  CHECK_NEAR(ax.mm_per_line, 25.4 / 525, 1e-12);
  CHECK_NEAR(ax.line_0_centre_along_mm, 25.4 / 525, 1e-12);
  CHECK_NEAR(ax.pixel_0_centre_across_mm,
             ft_get_across_mm_from_ccd_pixel(
               ft_get_ccd_pixel_from_output(2, 0, 12) + CENTRE_OF_12_CCD_PIXELS,
               6300, FT_DEFAULT_CCD_CENTRE_PIXEL),
             1e-12);
  CHECK_NEAR(ax.mm_per_pixel,
             ft_get_across_mm_from_ccd_pixel(
               ft_get_ccd_pixel_from_output(2, 1, 12) + CENTRE_OF_12_CCD_PIXELS,
               6300, FT_DEFAULT_CCD_CENTRE_PIXEL) -
               ax.pixel_0_centre_across_mm,
             1e-12);
}

static void test_1500_preview_detects_on_3x3_boxes_at_500_ppi(void) {
  const ft_preview* n = ft_find_preview("1500");
  double x0 = standard_window_start_mm();
  ft_axes ax;
  CHECK(
    lround((ft_get_ccd_pixel_from_mm(x0, 6000, FT_DEFAULT_CCD_CENTRE_PIXEL) -
            FT_CCD_PIXEL_AT_WINDOW_X_0) /
           n->bin) == 53);
  CHECK((53 + 1903) * n->bin <= FT_CCD_PIXELS_READ);
  ft_get_preview_axes(n, NULL, 53, FT_DEFAULT_CCD_CENTRE_PIXEL, &ax);
  CHECK_NEAR(ax.mm_per_line, 25.4 / 500, 1e-12);
  CHECK_NEAR(ax.line_0_centre_along_mm, 25.4 / 500, 1e-12);
  CHECK_NEAR(ax.mm_per_pixel, 25.4 / 500, 1e-9);
  CHECK_NEAR(ax.pixel_0_centre_across_mm,
             x0 + CENTRE_OF_12_CCD_PIXELS / 6000 * 25.4, 0.01);
}

static void test_1000_preview_detects_on_2x2_boxes_at_500_ppi(void) {
  const ft_preview* h = ft_find_preview("1000");
  double x0 = standard_window_start_mm();
  ft_axes ax;
  CHECK(
    lround((ft_get_ccd_pixel_from_mm(x0, 6000, FT_DEFAULT_CCD_CENTRE_PIXEL) -
            FT_CCD_PIXEL_AT_WINDOW_X_0) /
           h->bin) == 36);
  CHECK((36 + 1269) * h->bin <= FT_CCD_PIXELS_READ);
  ft_get_preview_axes(h, NULL, 36, FT_DEFAULT_CCD_CENTRE_PIXEL, &ax);
  CHECK_NEAR(ax.mm_per_line, 25.4 / 500, 1e-12);
  CHECK_NEAR(ax.line_0_centre_along_mm, 25.4 / 500, 1e-12);
  CHECK_NEAR(ax.mm_per_pixel, 25.4 / 500, 1e-9);
}

static void test_6000_crop_pair_is_in_focus_and_safe(void) {
  int64_t c, o;
  CHECK(ft_find_optics_positions(&ft_lens_default, 6000, &c, &o) == 0);
  CHECK(ft_are_positions_safe(c, o));
}

static void test_synthesized_previews_take_2_4_and_5_4_minutes(void) {
  const ft_preview* h = ft_find_preview("1000");
  const ft_preview* n = ft_find_preview("1500");
  CHECK_NEAR(ft_estimate_line_seconds(9133, h->bin), 145, 2);
  CHECK_NEAR(ft_estimate_line_seconds(13700, n->bin), 326, 2);
}

static const unsigned char FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73[] = {
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4c, 0x00, 0x00, 0x00, 0x50,
  0x1b, 0xd0, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x02, 0x9a, 0x00, 0x00, 0x12, 0xbb, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0c, 0x00, 0xe6, 0x00, 0x01, 0x00, 0x03, 0xe3, 0xd7,
  0x00, 0x0f, 0x52, 0xd6, 0x00, 0x00, 0x5f, 0xb4, 0x00, 0x00, 0x00, 0x02,
  0x00, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb4,
};

static void test_24x217_descriptor_moves_only_the_focus_pair_to_6300(void) {
  static const unsigned char CCD_259254_LENS_1005789[8] = {
    0x00, 0x03, 0xf4, 0xb6, 0x00, 0x0f, 0x58, 0xdd,
  };
  unsigned char d[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  int64_t cc = -1, op = -1, rc, ro;
  int i, same = 1;

  CHECK(sizeof FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73 ==
        FT_SET_WINDOW_DESCRIPTOR_BYTES);
  CHECK(FT_SET_WINDOW_CCD_BE32_OFFSET == 56 &&
        FT_SET_WINDOW_LENS_BE32_OFFSET == 60);
  memset(d, 0xa5, sizeof d);
  CHECK(ft_build_holder_preview_descriptor(
          FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73, &ft_lens_default,
          ft_find_holder("24x217"), d, &cc, &op) == 0);
  CHECK(cc == 259254 && op == 1005789);
  CHECK(ft_find_optics_positions(&ft_lens_default, 6300, &rc, &ro) == 0);
  CHECK(cc == rc && op == ro);
  CHECK(ft_get_lens_correction(&ft_lens_default, 6300) == 0);
  CHECK(ft_are_positions_safe(cc, op));
  CHECK(memcmp(d + 56, CCD_259254_LENS_1005789, 8) == 0);
  for(i = 0; i < FT_SET_WINDOW_DESCRIPTOR_BYTES; i++)
    if((i < 56 || i >= 64) &&
       d[i] != FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73[i])
      same = 0;
  CHECK(same);
  CHECK(d[58] != FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73[58] &&
        d[62] != FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73[62]);
}

static void test_3x6x6_descriptor_runs_its_ppi_and_length(void) {
  const ft_holder* holder = ft_find_holder("3x6x6");
  unsigned char d[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  int64_t cc = -1, op = -1, rc, ro;
  CHECK(holder != NULL);
  CHECK(ft_build_holder_preview_descriptor(
          FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73, &ft_lens_default,
          holder, d, &cc, &op) == 0);
  CHECK(ft_find_optics_positions(&ft_lens_default, holder->ppi * 12, &rc,
                                 &ro) == 0);
  CHECK(cc == rc && op == ro);
  CHECK(ft_read_big_endian32(d, FT_SET_WINDOW_CCD_BE32_OFFSET) == rc);
  CHECK(ft_read_big_endian32(d, FT_SET_WINDOW_LENS_BE32_OFFSET) == ro);
  CHECK(ft_read_big_endian32(d, FT_SET_WINDOW_RESOLUTION_BE32_OFFSET) ==
        0x0028b0ab);
  CHECK(ft_read_big_endian32(d, FT_SET_WINDOW_LINES_BE32_OFFSET) == 1979);
  CHECK(ft_read_big_endian32(d, FT_SET_WINDOW_DRUM_BE32_OFFSET) ==
        ft_read_big_endian32(FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73,
                             FT_SET_WINDOW_DRUM_BE32_OFFSET));
}

static void test_unusable_focus_curve_leaves_descriptor_untouched(void) {
  unsigned char d[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  int64_t cc = -1, op = -1;
  ft_lens bad = ft_lens_default;
  bad.pixel_pitch_inches = 0;
  memset(d, 0xa5, sizeof d);
  CHECK(ft_build_holder_preview_descriptor(
          FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73, &bad,
          ft_find_holder("24x217"), d, &cc, &op) == -1);
  CHECK(d[0] == 0xa5 && d[83] == 0xa5);
}

static void test_ccd_pixels_read_are_the_standard_previews_666_at_bin_12(void) {
  const ft_preview* standard = ft_find_preview("standard");
  CHECK(FT_CCD_PIXELS_READ == FT_PREVIEW_PIXEL_COUNT * standard->bin);
}

static void test_holder_end_is_its_end_mm_in_lines_at_the_resolution(void) {
  const ft_holder* standard = ft_find_holder("24x217");
  const ft_holder* medium = ft_find_holder("3x6x6");
  CHECK(ft_get_holder_end_lines(standard, 5250000) == 4795);
  CHECK(ft_get_holder_end_lines(standard, 10000000) == 9133);
  CHECK(ft_get_holder_end_lines(standard, 63000000) == 57543);
  CHECK(ft_get_holder_end_lines(medium, 5250000) == 3896);
  CHECK(ft_get_holder_end_lines(medium, 2666667) == 1979);
  for(int64_t ppi = 525; ppi <= 6300; ppi++) {
    uint32_t resolution = (uint32_t)(ppi * FT_RESOLUTION_FIELD_PER_PPI);
    CHECK(ft_get_holder_end_lines(standard, resolution) ==
          (int64_t)floor(232 / 25.4 * (double)ppi + 1e-9));
  }
}

static void test_holder_axes_put_pixel_0_in_holder_millimetres(void) {
  ft_preview at_266 = *ft_find_preview("standard");
  ft_axes six, standard, without_holder;
  at_266.ppi_along_and_across = 266.6667;
  ft_get_preview_axes(&at_266, ft_find_holder("3x6x6"), FT_PREVIEW_FIRST_PIXEL,
                      FT_DEFAULT_CCD_CENTRE_PIXEL, &six);
  CHECK_NEAR(six.pixel_0_centre_across_mm, -1.782, 0.01);
  double ccd_first_mm, ccd_last_mm;
  ft_get_holder_ccd_reach_mm(ft_find_holder("3x6x6"), 266.6667, 12,
                             FT_DEFAULT_CCD_CENTRE_PIXEL, &ccd_first_mm,
                             &ccd_last_mm);
  CHECK_NEAR(ccd_first_mm, -2.017, 0.01);
  ft_get_preview_axes(ft_find_preview("standard"), ft_find_holder("24x217"),
                      FT_PREVIEW_FIRST_PIXEL, FT_DEFAULT_CCD_CENTRE_PIXEL,
                      &standard);
  CHECK_NEAR(standard.pixel_0_centre_across_mm, 0.925, 0.001);
  ft_get_preview_axes(ft_find_preview("standard"), NULL, FT_PREVIEW_FIRST_PIXEL,
                      FT_DEFAULT_CCD_CENTRE_PIXEL, &without_holder);
  CHECK(memcmp(&standard, &without_holder, sizeof standard) == 0);
}

int main(void) {
  load_repo_holders();
  test_holder_end_is_its_end_mm_in_lines_at_the_resolution();
  test_o3150_preview_is_525_ppi_at_bin_6_for_3150_scans();
  test_find_preview_by_name_and_525_alias();
  test_synthesized_previews_use_the_6000_crop_optics();
  test_rgb_row_offset_divides_by_the_detection_box();
  test_standard_axes_centre_12_ccd_pixels_per_output_pixel();
  test_1500_preview_detects_on_3x3_boxes_at_500_ppi();
  test_1000_preview_detects_on_2x2_boxes_at_500_ppi();
  test_6000_crop_pair_is_in_focus_and_safe();
  test_synthesized_previews_take_2_4_and_5_4_minutes();
  test_24x217_descriptor_moves_only_the_focus_pair_to_6300();
  test_3x6x6_descriptor_runs_its_ppi_and_length();
  test_unusable_focus_curve_leaves_descriptor_untouched();
  test_ccd_pixels_read_are_the_standard_previews_666_at_bin_12();
  test_holder_axes_put_pixel_0_in_holder_millimetres();
  return TEST_DONE();
}
