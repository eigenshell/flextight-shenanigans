/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "qx_meta.h"
#include "test/ftest.h"

static const char META[] = "px=5000\nppi=3200.5\nbin=2\nx=-1\n";

static void test_a_key_gives_its_number(void) {
  CHECK_NEAR(qx_meta_number_or_minus1(META, strlen(META), "ppi"), 3200.5, 1e-9);
  CHECK(qx_meta_whole_number_or_minus1(META, strlen(META), "px") == 5000);
  CHECK(qx_meta_whole_number_or_minus1(META, strlen(META), "bin") == 2);
}

static void test_a_missing_key_is_minus_one(void) {
  CHECK(qx_meta_whole_number_or_minus1(META, strlen(META), "lines") == -1);
  CHECK(qx_meta_whole_number_or_minus1(NULL, 0, "px") == -1);
}

static void test_a_key_only_matches_the_whole_name(void) {
  static const char LONGER[] = "pxx=7\n";
  CHECK(qx_meta_whole_number_or_minus1(LONGER, strlen(LONGER), "px") == -1);
}

static void test_the_last_line_of_a_key_wins(void) {
  static const char TWICE[] = "px=10\npx=20\n";
  CHECK(qx_meta_whole_number_or_minus1(TWICE, strlen(TWICE), "px") == 20);
}

static void test_a_whole_number_drops_the_fraction(void) {
  CHECK(qx_meta_whole_number_or_minus1(META, strlen(META), "ppi") == 3200);
}

static void test_a_value_too_long_to_be_a_number_is_skipped(void) {
  static const char LONG_VALUE[] = "px=12345678901234567890123456789\n";
  CHECK(qx_meta_whole_number_or_minus1(LONG_VALUE, strlen(LONG_VALUE), "px") ==
        -1);
}

static void test_the_last_line_needs_no_newline(void) {
  static const char NO_NEWLINE[] = "bin=3";
  CHECK(qx_meta_whole_number_or_minus1(NO_NEWLINE, strlen(NO_NEWLINE), "bin") ==
        3);
}

static void test_a_number_past_a_whole_int64_is_minus_one(void) {
  static const char PAST[] = "a=1e30\nb=-1e30\nc=nan\nd=inf\n";
  CHECK(qx_meta_whole_number_or_minus1(PAST, strlen(PAST), "a") == -1);
  CHECK(qx_meta_whole_number_or_minus1(PAST, strlen(PAST), "b") == -1);
  CHECK(qx_meta_whole_number_or_minus1(PAST, strlen(PAST), "c") == -1);
  CHECK(qx_meta_whole_number_or_minus1(PAST, strlen(PAST), "d") == -1);
}

static void test_a_key_gives_its_text(void) {
  static const char WITH_TEXT[] = "holder=3x6x6\nppi=1\nholder=24x217\nx=\n";
  char text[8];
  CHECK(
    qx_meta_text(WITH_TEXT, strlen(WITH_TEXT), "holder", text, sizeof text));
  CHECK(strcmp(text, "24x217") == 0);
  CHECK(!qx_meta_text(WITH_TEXT, strlen(WITH_TEXT), "x", text, sizeof text));
  CHECK(text[0] == 0);
  CHECK(
    !qx_meta_text(WITH_TEXT, strlen(WITH_TEXT), "lines", text, sizeof text));
  CHECK(qx_meta_text(WITH_TEXT, strlen(WITH_TEXT), "holder", text, 6));
  CHECK(strcmp(text, "3x6x6") == 0);
  CHECK(!qx_meta_text(NULL, 0, "holder", text, sizeof text));
}

int main(void) {
  test_a_key_gives_its_text();
  test_a_key_gives_its_number();
  test_a_missing_key_is_minus_one();
  test_a_key_only_matches_the_whole_name();
  test_the_last_line_of_a_key_wins();
  test_a_whole_number_drops_the_fraction();
  test_a_value_too_long_to_be_a_number_is_skipped();
  test_the_last_line_needs_no_newline();
  test_a_number_past_a_whole_int64_is_minus_one();
  return TEST_DONE();
}
