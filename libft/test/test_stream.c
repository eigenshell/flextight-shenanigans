/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_develop.h"
#include "ft_stream.h"
#include "test/ftest.h"

enum { P = 37, L = 61, CL = 250, FIRST_CCD_PIXEL = 144 };
static unsigned short raw[L * P * 3], cal[CL * P * 3];

static unsigned rng = 12345;
static unsigned rnd(void) {
  rng = rng * 1103515245u + 12345u;
  return rng >> 8;
}

static int32_t develop_whole_image_turned(const unsigned short* raw_scan,
                                          const unsigned short* calibration,
                                          const char* faul,
                                          const ft_develop_options* o,
                                          ft_image* im, ft_err* e) {
  uint32_t aligned;
  float* t = ft_develop_transmittance_before_crop(
    raw_scan, L, P, calibration, CL, faul, strlen(faul), o, &aligned, e);
  if(t == NULL) return -1;
  int32_t rc = ft_crop_and_orient(t, aligned, P, o, im, e);
  free(t);
  return rc;
}

static void fill_noisy_calibration_and_clipping_scan(void) {
  int l, i;
  for(l = 0; l < CL; l++)
    for(i = 0; i < P * 3; i++)
      cal[l * P * 3 + i] =
        (unsigned short)(l < 200 ? 280 + (i * 7) % 40 + rnd() % 5
                                 : 3000 + (i * 131) % 3000 + rnd() % 9);
  for(i = 0; i < L * P * 3; i++) raw[i] = (unsigned short)(250 + rnd() % 6000);
}

static int get_ccd_pixel(int window_first_pixel, int output_pixel, int bin) {
  return (window_first_pixel + output_pixel) * bin + FIRST_CCD_PIXEL;
}

static void check_stream_matches_whole_image_develop_bit_for_bit(int bin) {
  const int red_faulty = 5, blue_faulty_first = 6, blue_faulty_last = 7;
  const int green_user_defect = 20;
  static float out[P * 3];
  int k = 12 / bin, x = 9, n = 0, l, i, c;
  char faul[200];
  ft_develop_options o;
  ft_defects d;
  ft_image im;
  ft_stream* s;
  ft_err e;
  int mismatch = 0;

  snprintf(faul, sizeof faul,
           "Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n"
           "%d\t+999\n",
           get_ccd_pixel(x, red_faulty, bin),
           get_ccd_pixel(x, blue_faulty_first, bin),
           get_ccd_pixel(x, blue_faulty_last, bin));
  d.count = 1;
  d.ccd_pixel[0] = get_ccd_pixel(x, green_user_defect, bin);
  d.channel_bits[0] = FT_DEFECT_GREEN;
  memset(&o, 0, sizeof o);
  o.window_first_pixel = x;
  o.bin = bin;
  o.user_defects_or_null = &d;

  ft_init_image(&im);
  CHECK(develop_whole_image_turned(raw, cal, faul, &o, &im, &e) == 0);
  CHECK((int)im.width == L - 2 * k && (int)im.height == P);

  s = ft_open_stream(P, cal, CL, faul, strlen(faul), &o, &e);
  CHECK(s != NULL);
  CHECK((int)ft_get_stream_row_spacing_lines(s) == k);
  for(l = 0; l < L; l++) {
    int rc = ft_push_stream_line(s, raw + (size_t)l * P * 3, out, &e);
    CHECK(rc == (l >= 2 * k));
    if(rc != 1) continue;
    for(c = 0; c < P; c++)
      for(i = 0; i < 3; i++)
        mismatch +=
          out[c * 3 + i] != im.pixels[((size_t)c * im.width + n) * 3 + i];
    n++;
  }
  CHECK(n == (int)im.width);
  CHECK(mismatch == 0);
  ft_close_stream(s);
  ft_free_image(&im);
}

static void test_stream_matches_whole_image_develop_at_every_bin(void) {
  static const int bins[] = {1, 2, 3, 4, 6, 12};
  int bi;
  for(bi = 0; bi < 6; bi++) {
    check_stream_matches_whole_image_develop_bit_for_bit(bins[bi]);
  }
}

static void test_stream_refuses_bin_0(void) {
  ft_develop_options o;
  ft_err e;
  memset(&o, 0, sizeof o);
  o.bin = 0;
  CHECK(ft_open_stream(P, cal, CL, NULL, 0, &o, &e) == NULL);
}

static void test_stream_refuses_a_calibration_that_does_not_split(void) {
  ft_develop_options o;
  ft_err e;
  memset(&o, 0, sizeof o);
  o.bin = 3;
  CHECK(ft_open_stream(P, cal, 5, NULL, 0, &o, &e) == NULL);
}

static void test_stream_refuses_64_user_defects_and_1_faulty_in_red(void) {
  ft_develop_options o;
  ft_defects many;
  ft_err e;
  int i;
  memset(&o, 0, sizeof o);
  o.bin = 3;
  many.count = FT_DEFECT_MAP_ENTRIES_MAX;
  for(i = 0; i < FT_DEFECT_MAP_ENTRIES_MAX; i++) {
    many.ccd_pixel[i] = 1000 + i;
    many.channel_bits[i] = FT_DEFECT_RED;
  }
  o.user_defects_or_null = &many;
  CHECK(ft_open_stream(P, cal, CL, "Faul Pixs\n100\t0\n999\t+999\n", 25, &o,
                       &e) == NULL);
}

static void test_close_stream_of_null_is_safe(void) {
  ft_close_stream(NULL);
  CHECK(1);
}

int main(void) {
  fill_noisy_calibration_and_clipping_scan();
  test_stream_matches_whole_image_develop_at_every_bin();
  test_stream_refuses_bin_0();
  test_stream_refuses_a_calibration_that_does_not_split();
  test_stream_refuses_64_user_defects_and_1_faulty_in_red();
  test_close_stream_of_null_is_safe();
  return TEST_DONE();
}
