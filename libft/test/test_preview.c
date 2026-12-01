/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_geom.h"
#include "ft_plan.h"
#include "ft_preview.h"
#include "test/ftest.h"

#define CENTRE_OF_12_CCD_PIXELS 5.5

static void test_o3150_preview_is_525_ppi_at_bin_6_for_3150_scans(void) {
  const ft_preview* o = ft_find_preview("o3150");
  CHECK(o != NULL &&
        o->ppi_along_and_across == 525.0 &&
        o->bin == 6 &&
        o->detection_box_factor == 1);
  CHECK(o->ppi_along_and_across * o->bin == 3150.0);
  CHECK(ft_get_preview_line_count(o) == 4795);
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

static void test_standard_window_is_the_holder_4795_lines_232_mm(void) {
  double x0, w, len;
  ft_get_preview_window(&x0, &w, &len);
  CHECK_NEAR(x0, 0.8979, 1e-3);
  CHECK_NEAR(x0 + w, 33.1196, 1e-3);
  CHECK_NEAR(len, 231.98, 1e-2);
  CHECK(ft_get_preview_line_count(ft_find_preview("standard")) == 4795);
  CHECK(ft_get_preview_line_count(ft_find_preview("1000")) == 9133);
  CHECK(ft_get_preview_line_count(ft_find_preview("1500")) == 13700);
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
  ft_get_preview_axes(ft_find_preview("standard"), 2, &ax);
  CHECK_NEAR(ax.mm_per_line, 25.4 / 525, 1e-12);
  CHECK_NEAR(ax.line_0_centre_along_mm, 25.4 / 525, 1e-12);
  CHECK_NEAR(
    ax.pixel_0_centre_across_mm,
    ft_get_across_mm_from_ccd_pixel(
      ft_get_ccd_pixel_from_output(2, 0, 12) + CENTRE_OF_12_CCD_PIXELS, 6300),
    1e-12);
  CHECK_NEAR(
    ax.mm_per_pixel,
    ft_get_across_mm_from_ccd_pixel(
      ft_get_ccd_pixel_from_output(2, 1, 12) + CENTRE_OF_12_CCD_PIXELS, 6300) -
      ax.pixel_0_centre_across_mm,
    1e-12);
}

static void test_1500_preview_detects_on_3x3_boxes_at_500_ppi(void) {
  const ft_preview* n = ft_find_preview("1500");
  double x0, w, len;
  ft_axes ax;
  ft_get_preview_window(&x0, &w, &len);
  CHECK(
    lround((ft_get_ccd_pixel_from_mm(x0, 6000) - FT_CCD_PIXEL_AT_WINDOW_X_0) /
           n->bin) == 53);
  CHECK((53 + 1903) * n->bin <= FT_CCD_PIXELS_READ);
  ft_get_preview_axes(n, 53, &ax);
  CHECK_NEAR(ax.mm_per_line, 25.4 / 500, 1e-12);
  CHECK_NEAR(ax.line_0_centre_along_mm, 25.4 / 500, 1e-12);
  CHECK_NEAR(ax.mm_per_pixel, 25.4 / 500, 1e-9);
  CHECK_NEAR(ax.pixel_0_centre_across_mm,
             x0 + CENTRE_OF_12_CCD_PIXELS / 6000 * 25.4, 0.01);
}

static void test_1000_preview_detects_on_2x2_boxes_at_500_ppi(void) {
  const ft_preview* h = ft_find_preview("1000");
  double x0, w, len;
  ft_axes ax;
  ft_get_preview_window(&x0, &w, &len);
  CHECK(
    lround((ft_get_ccd_pixel_from_mm(x0, 6000) - FT_CCD_PIXEL_AT_WINDOW_X_0) /
           h->bin) == 35);
  CHECK((35 + 1269) * h->bin <= FT_CCD_PIXELS_READ);
  ft_get_preview_axes(h, 35, &ax);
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
  CHECK_NEAR(ft_estimate_line_seconds(ft_get_preview_line_count(h), h->bin),
             145, 2);
  CHECK_NEAR(ft_estimate_line_seconds(ft_get_preview_line_count(n), n->bin),
             326, 2);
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

static void test_standard_descriptor_moves_only_the_focus_pair_to_6300(void) {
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
  CHECK(ft_build_standard_preview_descriptor(
          FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73, &ft_lens_default, d,
          &cc, &op) == 0);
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

static void test_unusable_focus_curve_leaves_descriptor_untouched(void) {
  unsigned char d[FT_SET_WINDOW_DESCRIPTOR_BYTES];
  int64_t cc = -1, op = -1;
  ft_lens bad = ft_lens_default;
  bad.pixel_pitch_inches = 0;
  memset(d, 0xa5, sizeof d);
  CHECK(ft_build_standard_preview_descriptor(
          FLEXCOLOR_525_SET_WINDOW_TRACE_5_SEQUENCE_73, &bad, d, &cc, &op) ==
        -1);
  CHECK(d[0] == 0xa5 && d[83] == 0xa5);
}

static void test_ccd_pixels_read_are_the_standard_previews_666_at_bin_12(void) {
  const ft_preview* standard = ft_find_preview("standard");
  CHECK(FT_CCD_PIXELS_READ == FT_PREVIEW_PIXEL_COUNT * standard->bin);
}

static void test_holder_end_is_4795_lines_at_525_ppi_cut_down_to_a_line(void) {
  CHECK(ft_get_holder_end_line(5250000) == 4795);
  CHECK(ft_get_holder_end_line(10000000) == 9133);
  CHECK(ft_get_holder_end_line(63000000) == 57540);
  CHECK(ft_get_holder_end_line(12345678) == 11275);
  for(int64_t ppi = 525; ppi <= 6300; ppi++) {
    uint32_t resolution = (uint32_t)(ppi * FT_RESOLUTION_FIELD_PER_PPI);
    CHECK(ft_get_holder_end_line(resolution) == 4795 * ppi / 525);
  }
}

int main(void) {
  test_holder_end_is_4795_lines_at_525_ppi_cut_down_to_a_line();
  test_o3150_preview_is_525_ppi_at_bin_6_for_3150_scans();
  test_find_preview_by_name_and_525_alias();
  test_synthesized_previews_use_the_6000_crop_optics();
  test_standard_window_is_the_holder_4795_lines_232_mm();
  test_rgb_row_offset_divides_by_the_detection_box();
  test_standard_axes_centre_12_ccd_pixels_per_output_pixel();
  test_1500_preview_detects_on_3x3_boxes_at_500_ppi();
  test_1000_preview_detects_on_2x2_boxes_at_500_ppi();
  test_6000_crop_pair_is_in_focus_and_safe();
  test_synthesized_previews_take_2_4_and_5_4_minutes();
  test_standard_descriptor_moves_only_the_focus_pair_to_6300();
  test_unusable_focus_curve_leaves_descriptor_untouched();
  test_ccd_pixels_read_are_the_standard_previews_666_at_bin_12();
  return TEST_DONE();
}
