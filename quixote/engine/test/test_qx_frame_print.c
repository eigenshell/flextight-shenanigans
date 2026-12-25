/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_emulsion.h"
#include "qx_frame_print.h"
#include "test/ftest.h"

static const ft_cmyd SOME_CLICKS = {1, -2, 3, 0};
static const ft_tone SOME_TONE = {5, 0, -7, 1};

static void test_the_bundle_keeps_what_the_caller_chose(void) {
  qx_frame_print print;
  ft_look_detail detail = ft_default_look_detail;
  detail.nr_sensor_sigmas = 2.5;
  qx_frame_print_init(&print, ft_get_emulsion_at(0), NULL, SOME_CLICKS,
                      SOME_TONE, 270, detail);
  CHECK(memcmp(&print.clicks, &SOME_CLICKS, sizeof SOME_CLICKS) == 0);
  CHECK(memcmp(&print.tone, &SOME_TONE, sizeof SOME_TONE) == 0);
  CHECK(print.clockwise_degrees == 270);
  CHECK_NEAR(print.detail.nr_sensor_sigmas, 2.5, 1e-12);
  CHECK(!print.prints_with_its_own_finish);
}

static void test_an_emulsion_without_a_finish_keeps_its_own_parameters(void) {
  const ft_emulsion* stock = ft_get_emulsion_at(0);
  qx_frame_print print;
  qx_frame_print_init(&print, stock, NULL, SOME_CLICKS, SOME_TONE, 0,
                      ft_default_look_detail);
  CHECK(qx_frame_print_emulsion(&print)->print_parameters ==
        stock->print_parameters);
}

static void test_a_copied_bundle_prints_with_its_own_copy_of_the_finish(void) {
  ft_finish_parameters finish;
  qx_frame_print print, copy;
  memset(&finish, 0x5a, sizeof finish);
  qx_frame_print_init(&print, ft_get_emulsion_at(0), &finish, SOME_CLICKS,
                      SOME_TONE, 90, ft_default_look_detail);
  copy = print;
  memset(&print, 0, sizeof print);
  CHECK(qx_frame_print_emulsion(&copy)->print_parameters == &copy.finish);
  CHECK(memcmp(&copy.finish, &finish, sizeof finish) == 0);
}

static void test_the_balance_is_set_apart_from_the_choice(void) {
  qx_frame_print print;
  ft_print_roll roll;
  ft_print_frame frame;
  memset(&roll, 0x11, sizeof roll);
  memset(&frame, 0x22, sizeof frame);
  qx_frame_print_init(&print, ft_get_emulsion_at(0), NULL, SOME_CLICKS,
                      SOME_TONE, 0, ft_default_look_detail);
  qx_frame_print_set_balance(&print, &roll, &frame);
  CHECK(memcmp(&print.balance_roll, &roll, sizeof roll) == 0);
  CHECK(memcmp(&print.balance_frame, &frame, sizeof frame) == 0);
  CHECK(print.clockwise_degrees == 0);
}

int main(void) {
  CHECK(ft_get_emulsion_at(0) != NULL);
  test_the_bundle_keeps_what_the_caller_chose();
  test_an_emulsion_without_a_finish_keeps_its_own_parameters();
  test_a_copied_bundle_prints_with_its_own_copy_of_the_finish();
  test_the_balance_is_set_apart_from_the_choice();
  return TEST_DONE();
}
