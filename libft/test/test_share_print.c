/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_share_print: the float format, the stats proxy, the print text, a
 * frame's own balance, the turn and a region's film base on a synthetic
 * negative. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_share_print.h"
#include "test/ftest.h"

/* do two recipes print alike (base, range, exposure, tint)? */
static int same_recipe(const ft_recipe* a, const ft_recipe* b) {
  int same = a->exposure == b->exposure;
  for(int c = 0; c < 3; c++) {
    same &= a->base_density[c] == b->base_density[c] &&
            a->range_density[c] == b->range_density[c] &&
            a->tint[c] == b->tint[c];
  }
  return same;
}

int main(void) {
  const ft_emulsion* em = ft_find_emulsion("generic-neg");
  static char text[FT_SHARE_TEXT_BYTES], t2[FT_SHARE_TEXT_BYTES];
  static const ft_look_detail none;
  static const ft_look_detail finish = {
    .nr_sensor = 1, .nr_chroma = 2, .sharpen = 0.5};
  char s[32];
  ft_image im, proxy;
  const ft_image* px[1];
  ft_print_frame pf;
  ft_print_roll roll;
  ft_recipe r;
  ft_print_auto a;
  ft_cmyd k = {0, 2, 0, -1};
  float base[3] = {0.2f, 0.4f, 0.6f};
  ft_err e;
  int x, y, len;

  CHECK(strcmp(ft_format_float(0.5f, s, sizeof s), "0.5") == 0);
  CHECK(strcmp(ft_format_float(0.1f, s, sizeof s), "0.1") == 0);
  CHECK(strcmp(ft_format_float(1.0f / 3, s, sizeof s), "0.33333334") == 0);
  CHECK(strcmp(ft_format_float(1234567.0f, s, sizeof s), "1234567") == 0);

  /* a 300 x 200 negative-ish frame: orange base, a soft gradient */
  CHECK(em != NULL);
  ft_init_image(&im);
  CHECK(ft_allocate_image(&im, 300, 200, &e) == 0);
  for(y = 0; y < 200; y++)
    for(x = 0; x < 300; x++) {
      float* p = im.pixels + ((size_t)y * 300 + x) * 3;
      float g = 0.15f + 0.4f * x / 300.0f + 0.1f * y / 200.0f;
      p[0] = 0.6f * g;
      p[1] = 0.4f * g;
      p[2] = 0.25f * g;
    }
  im.ppi = 1500;
  ft_init_image(&proxy);
  CHECK(ft_make_share_proxy(&im, &proxy, &e) == 0);
  CHECK(proxy.width <= FT_PRINT_STATS_EDGE_PIXELS && proxy.width == 300);
  px[0] = &proxy;
  CHECK(ft_measure_print_roll(em, base, px, 1, &pf, &roll, &e) == 0);

  /* the print text: emulsion and science first, the frame and its
   * clicks, the finish; snprintf's contract */
  CHECK(ft_make_print_recipe(em, &roll, &pf, k, &r, &a, NULL, &e) == 0);
  len = ft_format_share_print_text(text, sizeof text, em, 4, k, &a, &r, &none);
  CHECK(len == (int)strlen(text));
  CHECK(strncmp(text, "emulsion=generic-neg\nscience=", 29) == 0);
  CHECK(strstr(text, "\nframe=4\ncmyd=0 2 0 -1\n") != NULL);
  CHECK(strstr(text, "\nnr_sensor=0\nnr_chroma=0\nnr_grain=0\nsharpen=0\n") !=
        NULL);
  CHECK(ft_format_share_print_text(NULL, 0, em, 4, k, &a, &r, &none) == len);
  CHECK(ft_format_share_print_text(t2, sizeof t2, em, -1, k, &a, &r, &none) ==
        len - 8);
  ft_format_share_print_text(t2, sizeof t2, em, 4, k, &a, &r, &finish);
  CHECK(strstr(t2, "\nnr_sensor=1\nnr_chroma=2\nnr_grain=0\nsharpen=0.5\n") !=
        NULL);

  /* the pixels: a quarter turn clockwise, and back */
  {
    ft_image p, q, c;
    int same = 1;
    ft_init_image(&p);
    ft_init_image(&q);
    ft_init_image(&c);
    CHECK(ft_allocate_image(&p, 3, 2, &e) == 0);
    for(x = 0; x < 18; x++) p.pixels[x] = (float)x;
    CHECK(
      ft_rotate_image(&p, 90, &q, &e) == 0 && q.width == 2 && q.height == 3);
    /* the left column, bottom up, is the new top row */
    CHECK(q.pixels[0] == p.pixels[9] && q.pixels[3] == p.pixels[0]);
    CHECK(
      ft_rotate_image(&q, 270, &c, &e) == 0 && c.width == 3 && c.height == 2);
    for(y = 0; y < 18; y++) same &= c.pixels[y] == p.pixels[y];
    CHECK(same);
    ft_free_image(&c);
    CHECK(ft_rotate_image(&p, 180, &c, &e) == 0);
    CHECK(c.pixels[0] == p.pixels[15] && c.pixels[15] == p.pixels[0]);
    ft_free_image(&c);
    CHECK(ft_rotate_image(&p, 45, &c, &e) == -1);
    CHECK(strcmp(e.message, "rotate: 45 is not 0, 90, 180 or 270") == 0);
    ft_free_image(&p);
    ft_free_image(&q);
  }

  /* a frame's own balance: measured from the frame alone (a roll of
   * one), whatever else is on the strip; a roll's balance of the same
   * frame with another differs */
  {
    ft_image im2, proxy2;
    const ft_image* two[2];
    ft_print_frame pf1, pf2[2];
    ft_print_roll r1, r2;
    ft_recipe ra, rb;
    ft_init_image(&im2);
    ft_init_image(&proxy2);
    CHECK(ft_allocate_image(&im2, 300, 200, &e) == 0);
    for(x = 0; x < 300 * 200 * 3; x++) /* denser, greener */
      im2.pixels[x] = im.pixels[x] * (x % 3 == 1 ? 0.5f : 0.3f);
    CHECK(ft_make_share_proxy(&im2, &proxy2, &e) == 0);
    CHECK(ft_measure_share_balance(em, base, &proxy, &r1, &pf1, &e) == 0);
    CHECK(r1.reference_density == roll.reference_density &&
          pf1.mean_density[1] == pf.mean_density[1]);
    two[0] = &proxy;
    two[1] = &proxy2;
    CHECK(ft_measure_print_roll(em, base, two, 2, pf2, &r2, &e) == 0);
    CHECK(ft_make_print_recipe(em, &r1, &pf1, k, &ra, &a, NULL, &e) == 0);
    CHECK(ft_make_print_recipe(em, &r2, &pf2[0], k, &rb, &a, NULL, &e) == 0);
    CHECK(same_recipe(&ra, &r));
    CHECK(!same_recipe(&ra, &rb));
    ft_free_image(&proxy2);
    ft_free_image(&im2);
  }

  /* the film base of a region; the values are
   * ft_estimate_base_from_frames' before the base moved here */
  {
    static const double KNOWN[9] = {0.2076, 0.3979, 0.6021, 0.2076, 0.3979,
                                    0.6021, 0.2150, 0.4100, 0.6200};
    static double many[(FT_MAX_FRAMES + 1) * 3];
    ft_image im2, proxy2;
    const ft_image* two[2];
    float d[3];
    bool was_estimated = false;
    /* a roll of three: the median, frame 3's other base outvoted */
    CHECK(ft_choose_share_base(KNOWN, 3, px, 1, FT_RENDER_NEGATIVE, d,
                               &was_estimated, &e) == 0);
    CHECK(d[0] == 0.2076f && d[1] == 0.3979f && d[2] == 0.6021f);
    CHECK(!was_estimated);
    /* one frame alone: its own base */
    CHECK(ft_choose_share_base(KNOWN + 6, 1, px, 1, FT_RENDER_NEGATIVE, d, NULL,
                               &e) == 0);
    CHECK(d[0] == 0.215f && d[1] == 0.41f && d[2] == 0.62f);
    /* none known: estimated from the region's proxies */
    CHECK(ft_choose_share_base(NULL, 0, px, 1, FT_RENDER_NEGATIVE, d,
                               &was_estimated, &e) == 0);
    CHECK(was_estimated);
    CHECK(d[0] == 0.429500014f && d[1] == 0.605499983f && d[2] == 0.810500026f);
    ft_init_image(&im2);
    ft_init_image(&proxy2);
    CHECK(ft_allocate_image(&im2, 300, 200, &e) == 0);
    for(x = 0; x < 300 * 200 * 3; x++)
      im2.pixels[x] = im.pixels[x] * (x % 3 == 1 ? 0.5f : 0.3f);
    CHECK(ft_make_share_proxy(&im2, &proxy2, &e) == 0);
    two[0] = &proxy;
    two[1] = &proxy2;
    CHECK(ft_choose_share_base(NULL, 0, two, 2, FT_RENDER_NEGATIVE, d, NULL,
                               &e) == 0);
    CHECK(d[0] == 0.435499996f && d[1] == 0.611500025f && d[2] == 0.815500021f);
    ft_free_image(&proxy2);
    ft_free_image(&im2);
    CHECK(ft_choose_share_base(many, FT_MAX_FRAMES + 1, px, 1,
                               FT_RENDER_NEGATIVE, d, NULL, &e) == -1);
    CHECK(strcmp(e.message, "print: 65 film bases (at most 64)") == 0);
  }

  ft_free_image(&proxy);
  ft_free_image(&im);
  return TEST_DONE();
}
