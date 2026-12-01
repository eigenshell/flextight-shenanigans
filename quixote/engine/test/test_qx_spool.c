/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_spool: a spool's tail ends whole only with crop 0's END record
 * (stream.js's SD.wholes). */
#include <string.h>

#include "qx_spool.h"
#include "test/ftest.h"

/* bytes, then an END record of text after them -> its length */
static size_t with_end(uint8_t* tail, size_t at, const char* text,
                       uint8_t type) {
  size_t length = strlen(text);
  tail[at] = type;
  memset(tail + at + 1, 0, 4);
  tail[at + 5] = (uint8_t)length;
  tail[at + 6] = (uint8_t)(length >> 8);
  tail[at + 7] = 0;
  tail[at + 8] = 0;
  memcpy(tail + at + 9, text, length);
  return at + 9 + length;
}

static void test_ends_whole(void) {
  uint8_t tail[128];
  memset(tail, 0x41, sizeof tail);
  CHECK(qx_spool_ends_whole(
    tail, with_end(tail, 20, "crop=0 kept=3 wanted=3", QX_SPOOL_END)));
  CHECK(qx_spool_ends_whole(tail, with_end(tail, 0, "crop=0", QX_SPOOL_END)));
  CHECK(qx_spool_ends_whole(tail,
                            with_end(tail, 3, "crop=0\xc3\xa9", QX_SPOOL_END)));
  CHECK(qx_spool_ends_whole(tail, with_end(tail, 3,
                                           "\xef\xbb\xbf"
                                           "crop=0 kept=1",
                                           QX_SPOOL_END)));
  CHECK(!qx_spool_ends_whole(
    tail, with_end(tail, 20, "crop=1 kept=3", QX_SPOOL_END)));
  CHECK(
    !qx_spool_ends_whole(tail, with_end(tail, 20, "crop=01", QX_SPOOL_END)));
  CHECK(
    !qx_spool_ends_whole(tail, with_end(tail, 20, "crop=0_", QX_SPOOL_END)));
  CHECK(
    !qx_spool_ends_whole(tail, with_end(tail, 20, " crop=0", QX_SPOOL_END)));
  /* the last record no END: an image line */
  CHECK(!qx_spool_ends_whole(tail, with_end(tail, 20, "crop=0", 4)));
  /* shorter than a head */
  CHECK(!qx_spool_ends_whole(tail, 8));
  CHECK(!qx_spool_ends_whole(tail, 0));
  /* the first offset that fits decides: a byte 5 whose length reaches
   * the end, before the real record */
  size_t end = with_end(tail, 10, "crop=0 kept=1 wanted=1", QX_SPOOL_END);
  tail[0] = QX_SPOOL_END;
  tail[5] = (uint8_t)(end - 9);
  tail[6] = tail[7] = tail[8] = 0;
  CHECK(!qx_spool_ends_whole(tail, end));
}

int main(void) {
  test_ends_whole();
  return TEST_DONE();
}
