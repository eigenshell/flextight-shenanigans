/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_frame_print.h"
#include "test/ftest.h"

static int is_same_base_range_exposure_tint(const ft_recipe* a,
                                            const ft_recipe* b) {
  int same = a->print_exposure_stops == b->print_exposure_stops;
  for(int c = 0; c < 3; c++) {
    same &=
      a->base_or_slide_black_density[c] == b->base_or_slide_black_density[c] &&
      a->highlight_above_base_density[c] ==
        b->highlight_above_base_density[c] &&
      a->filtration_cc[c] == b->filtration_cc[c];
  }
  return same;
}

static const ft_emulsion* em;
static ft_image im, proxy;
static const ft_image* px[1];
static ft_print_frame pf;
static ft_print_roll roll;
static ft_recipe r;
static ft_print_auto a;
static const ft_cmyd k = {0, 2, 0, -1};
static const ft_tone NO_TONE = {0, 0, 0, 0};
static float base[3] = {0.2f, 0.4f, 0.6f};
static ft_err e;

static void test_float_format_is_the_shortest_that_reads_back(void) {
  char s[32];
  CHECK(strcmp(ft_format_shortest_round_trip_float(0.5f, s, sizeof s), "0.5") ==
        0);
  CHECK(strcmp(ft_format_shortest_round_trip_float(0.1f, s, sizeof s), "0.1") ==
        0);
  CHECK(strcmp(ft_format_shortest_round_trip_float(1.0f / 3, s, sizeof s),
               "0.33333334") == 0);
  CHECK(strcmp(ft_format_shortest_round_trip_float(1234567.0f, s, sizeof s),
               "1234567") == 0);
}

static void make_negative_orange_base_soft_gradient_300_by_200(void) {
  int x, y;
  em = ft_find_emulsion("generic-neg");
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
  im.output_ppi_or_0 = 1500;
}

static void test_print_proxy_is_at_most_the_stats_edge(void) {
  ft_init_image(&proxy);
  CHECK(ft_make_print_proxy(&im, &proxy, &e) == 0);
  CHECK(proxy.width <= FT_PRINT_STATS_PROXY_LONG_SIDE_PIXELS &&
        proxy.width == 300);
  px[0] = &proxy;
  CHECK(ft_measure_print_roll(em, base, px, 1, &pf, &roll, &e) == 0);
}

static void test_print_text_order_frame_line_finish_and_snprintf_length(void) {
  static char text[FT_FRAME_PRINT_TEXT_BYTES], t2[FT_FRAME_PRINT_TEXT_BYTES];
  static const ft_look_detail none;
  static const ft_look_detail finish = {
    .nr_sensor_sigmas = 1, .nr_chroma_times_sensor = 2, .sharpen_amount = 0.5};
  int len;
  CHECK(ft_make_print_recipe(em, &roll, &pf, k, &r, &a, NULL, &e) == 0);
  len = ft_format_frame_print_text(text, sizeof text, em, 4, k, NO_TONE, &a, &r,
                                   &none);
  CHECK(len == (int)strlen(text));
  CHECK(strncmp(text, "emulsion=generic-neg\nscience=", 29) == 0);
  CHECK(strstr(text, "\nframe=4\ncmyd=0 2 0 -1\nauto_exposure=") != NULL);
  ft_format_frame_print_text(t2, sizeof t2, em, 4, k, (ft_tone){5, 0, -7, 1},
                             &a, &r, &none);
  CHECK(strstr(t2, "\ncmyd=0 2 0 -1\ntone=5 0 -7 1\nauto_exposure=") != NULL);
  CHECK(strstr(text, "\nnr_sensor=0\nnr_chroma=0\nnr_grain=0\nsharpen=0\n") !=
        NULL);
  CHECK(ft_format_frame_print_text(NULL, 0, em, 4, k, NO_TONE, &a, &r, &none) ==
        len);
  int frame_line_bytes = 8;
  int no_frame_line = -1;
  CHECK(ft_format_frame_print_text(t2, sizeof t2, em, no_frame_line, k, NO_TONE,
                                   &a, &r, &none) == len - frame_line_bytes);
  ft_format_frame_print_text(t2, sizeof t2, em, 4, k, NO_TONE, &a, &r, &finish);
  CHECK(strstr(t2, "\nnr_sensor=1\nnr_chroma=2\nnr_grain=0\nsharpen=0.5\n") !=
        NULL);
}

static void test_default_look_detail_is_sensor_1_chroma_2_no_grain_no_sharpen(
  void) {
  CHECK(ft_default_look_detail.nr_sensor_sigmas == 1 &&
        ft_default_look_detail.nr_chroma_times_sensor == 2);
  CHECK(ft_default_look_detail.nr_grain_sigmas == 0 &&
        ft_default_look_detail.sharpen_amount == 0);
}

static void test_quarter_turn_clockwise_and_back(void) {
  {
    ft_image p, q, c;
    int same = 1, x, y;
    ft_init_image(&p);
    ft_init_image(&q);
    ft_init_image(&c);
    CHECK(ft_allocate_image(&p, 3, 2, &e) == 0);
    for(x = 0; x < 18; x++) p.pixels[x] = (float)x;
    CHECK(
      ft_rotate_image(&p, 90, &q, &e) == 0 && q.width == 2 && q.height == 3);
    bool is_left_column_bottom_up_the_new_top_row =
      q.pixels[0] == p.pixels[9] && q.pixels[3] == p.pixels[0];
    CHECK(is_left_column_bottom_up_the_new_top_row);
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
}

static void make_denser_greener(ft_image* im2) {
  for(int x = 0; x < 300 * 200 * 3; x++)
    im2->pixels[x] = im.pixels[x] * (x % 3 == 1 ? 0.5f : 0.3f);
}

static void test_frames_own_balance_ignores_the_rest_of_the_strip(void) {
  {
    ft_image im2, proxy2;
    const ft_image* two[2];
    ft_print_frame pf1, pf2[2];
    ft_print_roll r1, r2;
    ft_recipe ra, rb;
    ft_init_image(&im2);
    ft_init_image(&proxy2);
    CHECK(ft_allocate_image(&im2, 300, 200, &e) == 0);
    make_denser_greener(&im2);
    CHECK(ft_make_print_proxy(&im2, &proxy2, &e) == 0);
    CHECK(ft_measure_frame_balance(em, base, &proxy, &r1, &pf1, &e) == 0);
    CHECK(r1.balance_reference_density == roll.balance_reference_density &&
          pf1.mean_green_referenced_density_above_base[1] ==
            pf.mean_green_referenced_density_above_base[1]);
    two[0] = &proxy;
    two[1] = &proxy2;
    CHECK(ft_measure_print_roll(em, base, two, 2, pf2, &r2, &e) == 0);
    CHECK(ft_make_print_recipe(em, &r1, &pf1, k, &ra, &a, NULL, &e) == 0);
    CHECK(ft_make_print_recipe(em, &r2, &pf2[0], k, &rb, &a, NULL, &e) == 0);
    CHECK(is_same_base_range_exposure_tint(&ra, &r));
    CHECK(!is_same_base_range_exposure_tint(&ra, &rb));
    ft_free_image(&proxy2);
    ft_free_image(&im2);
  }
}

static void test_region_base_median_own_or_estimated_from_proxies(void) {
  {
    static const double KNOWN[9] = {0.2076, 0.3979, 0.6021, 0.2076, 0.3979,
                                    0.6021, 0.2150, 0.4100, 0.6200};
    static double many[(FT_MAX_FRAMES_PER_STRIP + 1) * 3];
    ft_image im2, proxy2;
    const ft_image* two[2];
    float d[3];
    bool was_estimated = false;
    CHECK(ft_choose_print_base(KNOWN, 3, px, 1, FT_RENDER_NEGATIVE, d,
                               &was_estimated, &e) == 0);
    CHECK(d[0] == 0.2076f && d[1] == 0.3979f && d[2] == 0.6021f);
    CHECK(!was_estimated);
    CHECK(ft_choose_print_base(KNOWN + 6, 1, px, 1, FT_RENDER_NEGATIVE, d, NULL,
                               &e) == 0);
    CHECK(d[0] == 0.215f && d[1] == 0.41f && d[2] == 0.62f);
    CHECK(ft_choose_print_base(NULL, 0, px, 1, FT_RENDER_NEGATIVE, d,
                               &was_estimated, &e) == 0);
    CHECK(was_estimated);
    CHECK(d[0] == 0.429500014f && d[1] == 0.605499983f && d[2] == 0.810500026f);
    ft_init_image(&im2);
    ft_init_image(&proxy2);
    CHECK(ft_allocate_image(&im2, 300, 200, &e) == 0);
    make_denser_greener(&im2);
    CHECK(ft_make_print_proxy(&im2, &proxy2, &e) == 0);
    two[0] = &proxy;
    two[1] = &proxy2;
    CHECK(ft_choose_print_base(NULL, 0, two, 2, FT_RENDER_NEGATIVE, d, NULL,
                               &e) == 0);
    CHECK(d[0] == 0.435499996f && d[1] == 0.611500025f && d[2] == 0.815500021f);
    ft_free_image(&proxy2);
    ft_free_image(&im2);
    CHECK(ft_choose_print_base(many, FT_MAX_FRAMES_PER_STRIP + 1, px, 1,
                               FT_RENDER_NEGATIVE, d, NULL, &e) == -1);
    CHECK(strcmp(e.message, "print: 65 film bases (at most 64)") == 0);
  }
}

int main(void) {
  test_float_format_is_the_shortest_that_reads_back();
  make_negative_orange_base_soft_gradient_300_by_200();
  test_print_proxy_is_at_most_the_stats_edge();
  test_print_text_order_frame_line_finish_and_snprintf_length();
  test_default_look_detail_is_sensor_1_chroma_2_no_grain_no_sharpen();
  test_quarter_turn_clockwise_and_back();
  test_frames_own_balance_ignores_the_rest_of_the_strip();
  test_region_base_median_own_or_estimated_from_proxies();
  ft_free_image(&proxy);
  ft_free_image(&im);
  return TEST_DONE();
}
