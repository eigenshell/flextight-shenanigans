/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_develop.h"
#include "ft_geom.h"
#include "test/ftest.h"

static void test_defect_map_reads_pixel_optional_channels_and_comments(void) {
  static const char txt[] =
    "# stuck column\n3021\n 400 g # green\n"
    "\n500 rb\n";
  ft_defects d;
  ft_err e;
  CHECK(ft_parse_defects(txt, sizeof txt - 1, &d, &e) == 0);
  CHECK(d.count == 3);
  CHECK(d.ccd_pixel[0] == 3021 && d.channel_bits[0] == 7);
  CHECK(d.ccd_pixel[1] == 400 && d.channel_bits[1] == 2);
  CHECK(d.ccd_pixel[2] == 500 && d.channel_bits[2] == 5);
  CHECK(ft_parse_defects("12 x\n", 5, &d, &e) == -1);
  CHECK(ft_parse_defects("abc\n", 4, &d, &e) == -1);
}

static void test_defect_map_past_64_entries_is_refused(void) {
  static char txt[8 * (FT_DEFECT_MAP_ENTRIES_MAX + 1)];
  size_t used = 0;
  ft_defects d;
  ft_err e;
  int i;
  for(i = 0; i < FT_DEFECT_MAP_ENTRIES_MAX; i++) {
    used += (size_t)snprintf(txt + used, sizeof txt - used, "%d\n", 100 + i);
  }
  CHECK(FT_DEFECT_MAP_ENTRIES_MAX == 64);
  CHECK(ft_parse_defects(txt, used, &d, &e) == 0);
  CHECK(d.count == FT_DEFECT_MAP_ENTRIES_MAX);
  used += (size_t)snprintf(txt + used, sizeof txt - used, "999\n");
  CHECK(ft_parse_defects(txt, used, &d, &e) == -1);
}

enum { L = 5, P = 4 };
static float scan[L * P * 3];

static float get_scan_value(int line, int pixel) {
  return (float)(line * 10 + pixel);
}

static void fill_scan(void) {
  int l, c;
  for(l = 0; l < L; l++)
    for(c = 0; c < P; c++) {
      scan[(l * P + c) * 3 + 0] = get_scan_value(l, c);
      scan[(l * P + c) * 3 + 1] = 0.5f;
      scan[(l * P + c) * 3 + 2] = -1;
    }
}

static void test_crop_and_orient_turns_ccd_pixels_into_rows(void) {
  ft_develop_options o;
  ft_image im;
  ft_err e;
  fill_scan();
  memset(&o, 0, sizeof o);
  ft_init_image(&im);
  CHECK(ft_crop_and_orient(scan, L, P, &o, &im, &e) == 0);
  CHECK(im.width == L && im.height == P);
  CHECK(im.pixels[(2 * L + 3) * 3] == get_scan_value(3, 2));
  ft_free_image(&im);
  o.crop_across_start_px = 1;
  o.crop_along_start_line = 2;
  o.crop_across_width_px = 2;
  o.crop_along_height_lines = 3;
  CHECK(ft_crop_and_orient(scan, L, P, &o, &im, &e) == 0);
  CHECK(im.width == 3 && im.height == 2);
  CHECK(im.pixels[0] == get_scan_value(2, 1));
  CHECK(im.pixels[(1 * 3 + 2) * 3] == get_scan_value(4, 2));
  ft_free_image(&im);
}

static void test_crop_width_0_or_below_keeps_the_whole_scan(void) {
  ft_develop_options o;
  ft_image im;
  ft_err e;
  fill_scan();
  memset(&o, 0, sizeof o);
  ft_init_image(&im);
  o.crop_across_start_px = 1;
  o.crop_along_start_line = 2;
  o.crop_across_width_px = -1;
  o.crop_along_height_lines = 3;
  CHECK(ft_crop_and_orient(scan, L, P, &o, &im, &e) == 0);
  CHECK(im.width == L && im.height == P);
  ft_free_image(&im);
}

static void test_crop_past_the_scan_is_refused(void) {
  ft_develop_options o;
  ft_image im;
  ft_err e;
  fill_scan();
  memset(&o, 0, sizeof o);
  ft_init_image(&im);
  o.crop_across_start_px = 1;
  o.crop_along_start_line = 2;
  o.crop_across_width_px = P;
  o.crop_along_height_lines = 3;
  CHECK(ft_crop_and_orient(scan, L, P, &o, &im, &e) == -1);
}

static void test_develop_flat_fields_repairs_a_faulty_pixel_aligns_and_crops(
  void) {
  enum { PX = 6, LN = 20, CL = 250, BIN = 6, K = 12 / BIN };
  enum { DARK_DN = 300, WHITE_DN = 4300, QUARTER_DN = 1300 };
  enum { FIRST_PIXEL = 10, STUCK_PIXEL = 3, FIRST_TABLE_PIXEL = 143 };
  static unsigned short raw[LN * PX * 3], cal[CL * PX * 3];
  ft_develop_options o;
  char faul[100];
  ft_image im;
  ft_err e;
  uint32_t aligned;
  float* t;
  int l, i, c;
  for(l = 0; l < CL; l++)
    for(i = 0; i < PX * 3; i++)
      cal[l * PX * 3 + i] = (unsigned short)(l < 200 ? DARK_DN : WHITE_DN);
  for(l = 0; l < LN; l++)
    for(c = 0; c < PX; c++)
      for(i = 0; i < 3; i++)
        raw[(l * PX + c) * 3 + i] = c == STUCK_PIXEL ? WHITE_DN : QUARTER_DN;
  memset(&o, 0, sizeof o);
  o.window_first_pixel = FIRST_PIXEL;
  o.bin = BIN;
  const int stuck = (FIRST_PIXEL + STUCK_PIXEL) * BIN + FIRST_TABLE_PIXEL + 2;
  snprintf(faul, sizeof faul,
           "Faul Pixs\n100\t0\n%d\t+999\n100\t0\n%d\t+999\n100\t0\n"
           "%d\t+999\n",
           stuck, stuck, stuck);
  t = ft_develop_transmittance_before_crop(raw, LN, PX, cal, CL, faul,
                                           strlen(faul), &o, &aligned, &e);
  CHECK(t != NULL && aligned == LN - 2 * K);
  ft_init_image(&im);
  CHECK(ft_crop_and_orient(t, aligned, PX, &o, &im, &e) == 0);
  free(t);
  CHECK(im.width == LN - 2 * K && im.height == PX);
  CHECK_NEAR(im.pixels[(3 * im.width + 5) * 3 + 1], 0.25, 1e-6);
  CHECK_NEAR(im.pixels[(0 * im.width + 0) * 3 + 2], 0.25, 1e-6);
  ft_free_image(&im);
}

int main(void) {
  test_defect_map_reads_pixel_optional_channels_and_comments();
  test_crop_and_orient_turns_ccd_pixels_into_rows();
  test_crop_width_0_or_below_keeps_the_whole_scan();
  test_crop_past_the_scan_is_refused();
  test_develop_flat_fields_repairs_a_faulty_pixel_aligns_and_crops();
  test_defect_map_past_64_entries_is_refused();
  return TEST_DONE();
}
