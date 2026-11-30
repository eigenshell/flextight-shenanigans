/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_fields: the engine's key=value texts (ftweb.c's ftw_text) as the
 * JSON the page reads. */
#include <stdlib.h>
#include <string.h>

#include "qx_fields.h"
#include "test/ftest.h"

/* text's JSON is want, byte for byte */
static int fields_are(const char* text, const char* want) {
  char* got = qx_fields_json(text);
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "said %s\n", got ? got : "(null)");
  free(got);
  return same;
}

static void test_fields(void) {
  /* ftw_preview_frame's, ftw_dng_begin's, ftw_render_begin's,
   * ftw_look_print's */
  CHECK(
    fields_are("columns=640\nrows=480\n", "{\"columns\":640,\"rows\":480}"));
  CHECK(fields_are("box=0 12 3000 2000\nppi=3200\n",
                   "{\"box\":[0,12,3000,2000],\"ppi\":3200}"));
  CHECK(fields_are("rows=10\ncolumns=20\ndata=8796093022208\nrow_bytes=120\n",
                   "{\"rows\":10,\"columns\":20,\"data\":8796093022208,"
                   "\"row_bytes\":120}"));
  CHECK(fields_are("orientation=6\n", "{\"orientation\":6}"));
  CHECK(fields_are("", "{}"));
  /* no newline at the end; a negative; leading zeros dropped */
  CHECK(fields_are("a=-3\nb=007", "{\"a\":-3,\"b\":7}"));
  /* not fields: left out */
  CHECK(fields_are("x=1.5\ny=\n=4\nz=1  2\nw=a\nv=1 \nok=2\n", "{\"ok\":2}"));
  /* a key again: its first place, its last value */
  CHECK(fields_are("a=1\nb=2\na=3\n", "{\"a\":3,\"b\":2}"));
}

int main(void) {
  test_fields();
  return TEST_DONE();
}
