/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "ft_develop.h"
#include "ft_geom.h"
#include "test/ftest.h"

int main(void) {
  ft_err e;

  /* defect map: pixel, optional channels, comments */
  {
    static const char txt[] =
      "# stuck column\n3021\n 400 g # green\n"
      "\n500 rb\n";
    ft_defects d;
    CHECK(ft_parse_defects(txt, sizeof txt - 1, &d, &e) == 0);
    CHECK(d.count == 3);
    CHECK(d.ccd_pixel[0] == 3021 && d.channels[0] == 7);
    CHECK(d.ccd_pixel[1] == 400 && d.channels[1] == 2);
    CHECK(d.ccd_pixel[2] == 500 && d.channels[2] == 5);
    CHECK(ft_parse_defects("12 x\n", 5, &d, &e) == -1);
    CHECK(ft_parse_defects("abc\n", 4, &d, &e) == -1);
  }

  /* crop + orient: image row = CCD pixel, column = scan line */
  {
    enum { L = 5, P = 4 };
    float t[L * P * 3];
    ft_develop_options o;
    ft_image im;
    int l, c;
    for(l = 0; l < L; l++)
      for(c = 0; c < P; c++) {
        t[(l * P + c) * 3 + 0] = (float)(l * 10 + c);
        t[(l * P + c) * 3 + 1] = 0.5f;
        t[(l * P + c) * 3 + 2] = -1;
      }
    memset(&o, 0, sizeof o);
    ft_init_image(&im);
    CHECK(ft_crop_and_orient(t, L, P, &o, &im, &e) == 0);
    CHECK(im.width == L && im.height == P);
    CHECK(im.pixels[(2 * L + 3) * 3] == 32); /* row 2 = px 2, col 3 */
    ft_free_image(&im);
    o.crop_x = 1;
    o.crop_y = 2;
    o.crop_width = 2;
    o.crop_height = 3;
    CHECK(ft_crop_and_orient(t, L, P, &o, &im, &e) == 0);
    CHECK(im.width == 3 && im.height == 2);
    CHECK(im.pixels[0] == 21);               /* line 2, px 1 */
    CHECK(im.pixels[(1 * 3 + 2) * 3] == 42); /* line 4, px 2 */
    ft_free_image(&im);
    o.crop_width = 4; /* 1 + 4 > 4 px */
    CHECK(ft_crop_and_orient(t, L, P, &o, &im, &e) == -1);
  }

  /* develop end to end: flat-field, a user defect, alignment, crop */
  {
    enum { P = 6, L = 20, CL = 250, BIN = 6, K = 12 / BIN };
    static unsigned short raw[L * P * 3], cal[CL * P * 3];
    ft_develop_options o;
    ft_defects d;
    ft_image im;
    uint32_t aligned;
    float* t;
    int l, i, c;
    for(l = 0; l < CL; l++)
      for(i = 0; i < P * 3; i++)
        cal[l * P * 3 + i] = (unsigned short)(l < 200 ? 300 : 4300);
    for(l = 0; l < L; l++)
      for(c = 0; c < P; c++)
        for(i = 0; i < 3; i++) /* T = 0.25, px 3 stuck white */
          raw[(l * P + c) * 3 + i] = c == 3 ? 4300 : 1300;
    memset(&o, 0, sizeof o);
    o.first_pixel = 10;
    o.bin = BIN;
    /* output px 3 covers CCD (10 + 3) * 6 + 144 = 222 .. 227 */
    d.count = 1;
    d.ccd_pixel[0] = 224;
    d.channels[0] = 7;
    o.defects = &d;
    t = ft_develop_transmittance(raw, L, P, cal, CL, NULL, 0, &o, &aligned, &e);
    CHECK(t != NULL && aligned == L - 2 * K);
    ft_init_image(&im);
    CHECK(ft_crop_and_orient(t, aligned, P, &o, &im, &e) == 0);
    free(t);
    CHECK(im.width == L - 2 * K && im.height == P);
    CHECK_NEAR(im.pixels[(3 * im.width + 5) * 3 + 1], 0.25, 1e-6);
    CHECK_NEAR(im.pixels[(0 * im.width + 0) * 3 + 2], 0.25, 1e-6);
    ft_free_image(&im);
  }
  return TEST_DONE();
}
