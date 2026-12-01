/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>

#include "ft_stats.h"
#include "test/ftest.h"

static void test_kth_smallest_of_unsorted_list_with_repeats(void) {
  static const float FLOATS[] = {5, 1, 4, 1, 5, 9, 2, 6, 5, 3};
  static const float SORTED_FLOATS[] = {1, 1, 2, 3, 4, 5, 5, 5, 6, 9};
  int64_t count = (int64_t)(sizeof FLOATS / sizeof FLOATS[0]);
  for(int64_t k = 0; k < count; k++) {
    float values[sizeof FLOATS / sizeof FLOATS[0]];
    for(int64_t index = 0; index < count; index++) {
      values[index] = FLOATS[index];
    }
    CHECK(ft_select_kth_float(values, count, k) == SORTED_FLOATS[k]);
  }
  float single = 0.25f;
  CHECK(ft_select_kth_float(&single, 1, 0) == 0.25f);
}

static void test_clamp_limits_to_low_and_high(void) {
  CHECK(ft_clamp(-1, 0, 10) == 0);
  CHECK(ft_clamp(11, 0, 10) == 10);
  CHECK(ft_clamp(2.5, 0, 10) == 2.5);
  CHECK(ft_clamp(0, 0, 10) == 0);
}

static void test_srgb_curves_clamp_to_0_and_exactly_1(void) {
  CHECK(ft_encode_srgb(-0.5) == 0 && ft_encode_srgb(1) == 1);
  CHECK(ft_encode_srgb(2) == 1);
  CHECK(ft_decode_srgb(-0.5) == 0 && ft_decode_srgb(1) == 1);
  CHECK(ft_decode_srgb(2) == 1);
}

int main(void) {
  test_kth_smallest_of_unsorted_list_with_repeats();
  test_clamp_limits_to_low_and_high();
  test_srgb_curves_clamp_to_0_and_exactly_1();
  return TEST_DONE();
}
