/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "qx_spool.h"
#include "test/ftest.h"

#define WIRE_HEAD_BYTES 9
#define WIRE_RECORD_TYPE_IMAGE 4
#define WIRE_RECORD_TYPE_END 5

static size_t put_record_returning_its_end(uint8_t* tail, size_t at,
                                           const char* text, uint8_t type) {
  size_t length = strlen(text);
  uint8_t* head = tail + at;
  head[QX_SPOOL_HEAD_TYPE_OFFSET] = type;
  memset(head + QX_SPOOL_HEAD_INDEX_OFFSET, 0, 4);
  head[QX_SPOOL_HEAD_LENGTH_OFFSET] = (uint8_t)length;
  head[QX_SPOOL_HEAD_LENGTH_OFFSET + 1] = (uint8_t)(length >> 8);
  head[QX_SPOOL_HEAD_LENGTH_OFFSET + 2] = 0;
  head[QX_SPOOL_HEAD_LENGTH_OFFSET + 3] = 0;
  memcpy(head + QX_SPOOL_RECORD_HEAD_BYTES, text, length);
  return at + QX_SPOOL_RECORD_HEAD_BYTES + length;
}

static bool ends_whole_with_end_record(size_t at, const char* text) {
  uint8_t tail[128];
  memset(tail, 0x41, sizeof tail);
  size_t end =
    put_record_returning_its_end(tail, at, text, QX_SPOOL_RECORD_TYPE_END);
  return qx_spool_ends_whole(tail, end);
}

static void test_record_head_and_end_type_are_the_wire_formats(void) {
  CHECK(QX_SPOOL_RECORD_TYPE_END == WIRE_RECORD_TYPE_END);
  CHECK(QX_SPOOL_RECORD_HEAD_BYTES == WIRE_HEAD_BYTES);
}

static void test_an_end_of_crop_0_ends_whole(void) {
  CHECK(ends_whole_with_end_record(20, "crop=0 kept=3 wanted=3"));
  CHECK(ends_whole_with_end_record(0, "crop=0"));
}

static void test_a_non_ascii_byte_after_crop_0_ends_the_word(void) {
  CHECK(ends_whole_with_end_record(3, "crop=0\xc3\xa9"));
}

static void test_a_byte_order_mark_before_crop_0_is_dropped(void) {
  CHECK(ends_whole_with_end_record(3,
                                   "\xef\xbb\xbf"
                                   "crop=0 kept=1"));
}

static void test_another_crop_or_a_longer_word_does_not_end_whole(void) {
  CHECK(ends_whole_with_end_record(20, "crop=1 kept=3") == false);
  CHECK(ends_whole_with_end_record(20, "crop=01") == false);
  CHECK(ends_whole_with_end_record(20, "crop=0_") == false);
  CHECK(ends_whole_with_end_record(20, " crop=0") == false);
}

static void test_an_image_line_last_does_not_end_whole(void) {
  uint8_t tail[128];
  memset(tail, 0x41, sizeof tail);
  CHECK(!qx_spool_ends_whole(
    tail,
    put_record_returning_its_end(tail, 20, "crop=0", WIRE_RECORD_TYPE_IMAGE)));
}

static void test_a_tail_shorter_than_a_head_does_not_end_whole(void) {
  uint8_t tail[128];
  memset(tail, 0x41, sizeof tail);
  CHECK(!qx_spool_ends_whole(tail, QX_SPOOL_RECORD_HEAD_BYTES - 1));
  CHECK(!qx_spool_ends_whole(tail, 0));
}

static void test_the_first_offset_whose_length_reaches_the_end_decides(void) {
  uint8_t tail[128];
  memset(tail, 0x41, sizeof tail);
  size_t end = put_record_returning_its_end(tail, 10, "crop=0 kept=1 wanted=1",
                                            QX_SPOOL_RECORD_TYPE_END);
  tail[QX_SPOOL_HEAD_TYPE_OFFSET] = QX_SPOOL_RECORD_TYPE_END;
  tail[QX_SPOOL_HEAD_LENGTH_OFFSET] =
    (uint8_t)(end - QX_SPOOL_RECORD_HEAD_BYTES);
  tail[QX_SPOOL_HEAD_LENGTH_OFFSET + 1] = 0;
  tail[QX_SPOOL_HEAD_LENGTH_OFFSET + 2] = 0;
  tail[QX_SPOOL_HEAD_LENGTH_OFFSET + 3] = 0;
  CHECK(!qx_spool_ends_whole(tail, end));
}

int main(void) {
  test_record_head_and_end_type_are_the_wire_formats();
  test_an_end_of_crop_0_ends_whole();
  test_a_non_ascii_byte_after_crop_0_ends_the_word();
  test_a_byte_order_mark_before_crop_0_is_dropped();
  test_another_crop_or_a_longer_word_does_not_end_whole();
  test_an_image_line_last_does_not_end_whole();
  test_a_tail_shorter_than_a_head_does_not_end_whole();
  test_the_first_offset_whose_length_reaches_the_end_decides();
  return TEST_DONE();
}
