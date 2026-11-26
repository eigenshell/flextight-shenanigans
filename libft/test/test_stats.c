/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_stats: k-th smallest, clamp. */
#include <stdint.h>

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

  CHECK(ft_clamp(-1, 0, 10) == 0);
  CHECK(ft_clamp(11, 0, 10) == 10);
  CHECK(ft_clamp(2.5, 0, 10) == 2.5);
  CHECK(ft_clamp(0, 0, 10) == 0);
  return TEST_DONE();
}
