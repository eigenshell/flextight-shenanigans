/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_fields.h"
#include "test/ftest.h"

static int fields_are(const char* text, const char* want) {
  char* got = qx_fields_json(text);
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "said %s\n", got ? got : "(null)");
  free(got);
  return same;
}

static void test_preview_dng_render_and_look_texts_read_as_json(void) {
  CHECK(
    fields_are("columns=640\nrows=480\n", "{\"columns\":640,\"rows\":480}"));
  CHECK(fields_are("box=0 12 3000 2000\nppi=3200\n",
                   "{\"box\":[0,12,3000,2000],\"ppi\":3200}"));
  CHECK(fields_are("rows=10\ncolumns=20\ndata=8796093022208\nrow_bytes=120\n",
                   "{\"rows\":10,\"columns\":20,\"data\":8796093022208,"
                   "\"row_bytes\":120}"));
  CHECK(fields_are("orientation=6\n", "{\"orientation\":6}"));
  CHECK(fields_are("", "{}"));
}

static void test_no_final_newline_negatives_and_leading_zeros_dropped(void) {
  CHECK(fields_are("a=-3\nb=007", "{\"a\":-3,\"b\":7}"));
}

static void test_lines_that_are_not_whole_number_fields_are_left_out(void) {
  CHECK(fields_are("x=1.5\ny=\n=4\nz=1  2\nw=a\nv=1 \nok=2\n", "{\"ok\":2}"));
}

static void test_a_key_again_keeps_its_first_place_and_its_last_value(void) {
  CHECK(fields_are("a=1\nb=2\na=3\n", "{\"a\":3,\"b\":2}"));
}

int main(void) {
  test_preview_dng_render_and_look_texts_read_as_json();
  test_no_final_newline_negatives_and_leading_zeros_dropped();
  test_lines_that_are_not_whole_number_fields_are_left_out();
  test_a_key_again_keeps_its_first_place_and_its_last_value();
  return TEST_DONE();
}
