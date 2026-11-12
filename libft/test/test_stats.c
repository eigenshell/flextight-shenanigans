/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_stats: k-th smallest (float and double), qsort's comparison, clamp. */
#include <stdint.h>
#include <stdlib.h>

#include "ft_stats.h"
#include "test/ftest.h"

int main(void) {
  /* every k of an unsorted list with repeats */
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

  static const double DOUBLES[] = {0.5, -2, 3.25, 0.5, 10, -7.5, 1e-9};
  static const double SORTED_DOUBLES[] = {-7.5, -2, 1e-9, 0.5, 0.5, 3.25, 10};
  count = (int64_t)(sizeof DOUBLES / sizeof DOUBLES[0]);
  for(int64_t k = 0; k < count; k++) {
    double values[sizeof DOUBLES / sizeof DOUBLES[0]];
    for(int64_t index = 0; index < count; index++) {
      values[index] = DOUBLES[index];
    }
    CHECK(ft_select_kth_double(values, count, k) == SORTED_DOUBLES[k]);
  }

  /* qsort with the comparison sorts ascending */
  double list[] = {3, -1, 2, 2, 0};
  qsort(list, 5, sizeof list[0], ft_compare_doubles);
  CHECK(list[0] == -1 &&
        list[1] == 0 &&
        list[2] == 2 &&
        list[3] == 2 &&
        list[4] == 3);
  double low = 1, high = 2;
  CHECK(ft_compare_doubles(&low, &high) == -1);
  CHECK(ft_compare_doubles(&high, &low) == 1);
  CHECK(ft_compare_doubles(&low, &low) == 0);

  CHECK(ft_clamp(-1, 0, 10) == 0);
  CHECK(ft_clamp(11, 0, 10) == 10);
  CHECK(ft_clamp(2.5, 0, 10) == 2.5);
  CHECK(ft_clamp(0, 0, 10) == 0);
  return TEST_DONE();
}
