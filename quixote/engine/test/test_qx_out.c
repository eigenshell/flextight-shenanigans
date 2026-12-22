/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_out.h"
#include "test/ftest.h"

static int32_t append_printf(qx_out* out, const char* format, ...) {
  va_list arguments;
  int32_t status;
  va_start(arguments, format);
  status = qx_out_append_vprintf(out, format, arguments, NULL);
  va_end(arguments);
  return status;
}

static void test_a_cleared_buffer_is_empty_and_starts_with_nul(void) {
  qx_out out = {NULL, 0, 0};
  CHECK(qx_out_append_bytes(&out, "abc", 3, NULL) == 0);
  qx_out_clear(&out);
  CHECK(out.length == 0);
  CHECK(out.bytes[0] == 0);
  qx_out_free(&out);
  CHECK(out.bytes == NULL && out.capacity == 0);
}

static void test_bytes_appended_in_turns_come_out_in_order(void) {
  qx_out out = {NULL, 0, 0};
  CHECK(qx_out_append_bytes(&out, "frame ", 6, NULL) == 0);
  CHECK(qx_out_append_bytes(&out, "12", 2, NULL) == 0);
  CHECK(out.length == 8);
  CHECK(memcmp(out.bytes, "frame 12", 8) == 0);
  qx_out_free(&out);
}

static void test_growing_past_the_first_capacity_keeps_the_bytes(void) {
  qx_out out = {NULL, 0, 0};
  size_t i;
  for(i = 0; i < 3000; i++) CHECK(qx_out_append_bytes(&out, "x", 1, NULL) == 0);
  CHECK(out.length == 3000);
  CHECK(out.capacity >= 3001);
  CHECK(out.bytes[0] == 'x' && out.bytes[2999] == 'x');
  qx_out_free(&out);
}

static void test_printf_appends_its_text_and_counts_its_length(void) {
  qx_out out = {NULL, 0, 0};
  CHECK(append_printf(&out, "%d-%s", 42, "scan") == 0);
  CHECK(out.length == 7);
  CHECK(memcmp(out.bytes, "42-scan", 7) == 0);
  qx_out_free(&out);
}

static void test_json_string_quotes_and_escapes_like_the_page_expects(void) {
  qx_out out = {NULL, 0, 0};
  CHECK(qx_out_append_json_string(&out, "a\"b\\c\n", NULL) == 0);
  CHECK(out.length == 15);
  CHECK(memcmp(out.bytes, "\"a\\\"b\\\\c\\u000a\"", 15) == 0);
  qx_out_free(&out);
}

static void test_json_string_of_nothing_is_two_quotes(void) {
  qx_out out = {NULL, 0, 0};
  CHECK(qx_out_append_json_string(&out, "", NULL) == 0);
  CHECK(out.length == 2);
  CHECK(memcmp(out.bytes, "\"\"", 2) == 0);
  qx_out_free(&out);
}

static void test_starting_again_drops_the_old_bytes_and_takes_only_the_room(
  void) {
  qx_out out = {NULL, 0, 0};
  CHECK(qx_out_append_bytes(&out, "abc", 3, NULL) == 0);
  CHECK(qx_out_start_again_with_room_for(&out, 5000, NULL) == 0);
  CHECK(out.length == 0);
  CHECK(out.capacity == 5001);
  uint8_t* room = out.bytes;
  memset(room, 'x', 5000);
  qx_out_set_length(&out, 4999);
  CHECK(qx_out_append_bytes(&out, "y", 1, NULL) == 0);
  CHECK(out.bytes == room && out.length == 5000);
  qx_out_free(&out);
}

int main(void) {
  test_a_cleared_buffer_is_empty_and_starts_with_nul();
  test_bytes_appended_in_turns_come_out_in_order();
  test_growing_past_the_first_capacity_keeps_the_bytes();
  test_printf_appends_its_text_and_counts_its_length();
  test_json_string_quotes_and_escapes_like_the_page_expects();
  test_json_string_of_nothing_is_two_quotes();
  test_starting_again_drops_the_old_bytes_and_takes_only_the_room();
  return TEST_DONE();
}
