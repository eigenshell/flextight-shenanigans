/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_version.h"
#include "test/ftest.h"

static void test_release_name_is_the_pinned_wire_literal(void) {
  CHECK(strcmp(FT_VERSION, "1.0.0-alpha1") == 0);
  CHECK(
    FT_VERSION_MAJOR == 1 && FT_VERSION_MINOR == 0 && FT_VERSION_PATCH == 0);
}

int main(void) {
  test_release_name_is_the_pinned_wire_literal();
  return TEST_DONE();
}
