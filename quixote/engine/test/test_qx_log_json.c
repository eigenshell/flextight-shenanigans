/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "qx_json.h"
#include "qx_log_json.h"
#include "test/ftest.h"

static bool text_becomes(const char* bytes, size_t length, const char* want) {
  qx_out out = {NULL, 0, 0};
  qx_log_text text = {(const uint8_t*)bytes, length};
  ft_err error = {""};
  bool same = qx_log_append_text(&out, text, &error) == 0 &&
              out.length == strlen(want) &&
              memcmp(out.bytes, want, out.length) == 0;
  if(same == false)
    fprintf(stderr, "gave %.*s\n", (int)out.length,
            out.bytes ? (const char*)out.bytes : "");
  qx_out_free(&out);
  return same;
}

static void test_text_is_quoted_and_escaped(void) {
  CHECK(text_becomes("", 0, "\"\""));
  CHECK(text_becomes("abc", 3, "\"abc\""));
  CHECK(text_becomes("a\"b", 3, "\"a\\\"b\""));
  CHECK(text_becomes("a\\b", 3, "\"a\\\\b\""));
  CHECK(text_becomes("a\nb<c>", 6, "\"a\\u000ab<c>\""));
  CHECK(text_becomes("\x1f\x7f", 2, "\"\\u001f\x7f\""));
  CHECK(text_becomes("\xc3\xa9", 2, "\"\xc3\xa9\""));
}

static void test_a_nul_byte_is_written_as_an_escape(void) {
  CHECK(text_becomes("a\0b", 3, "\"a\\u0000b\""));
  CHECK(text_becomes("\0", 1, "\"\\u0000\""));
  CHECK(text_becomes("\0\0", 2, "\"\\u0000\\u0000\""));
}

static void test_the_body_has_no_quotes(void) {
  qx_out out = {NULL, 0, 0};
  qx_log_text text = {(const uint8_t*)"x\"", 2};
  ft_err error = {""};
  CHECK(qx_log_append_text_body(&out, text, &error) == 0);
  CHECK(out.length == 3 && memcmp(out.bytes, "x\\\"", 3) == 0);
  qx_out_free(&out);
}

static void test_every_byte_text_parses_back_to_itself(void) {
  uint8_t bytes[128];
  for(size_t i = 0; i < sizeof bytes; i++) bytes[i] = (uint8_t)i;
  qx_out out = {NULL, 0, 0};
  qx_log_text text = {bytes, sizeof bytes};
  ft_err error = {""};
  CHECK(qx_log_append_text(&out, text, &error) == 0);
  qx_json* parsed = qx_json_parse((const char*)out.bytes, out.length, &error);
  CHECK(parsed != NULL);
  CHECK(parsed->type == QX_JSON_STRING);
  CHECK(parsed->string_length == sizeof bytes);
  CHECK(memcmp(parsed->string, bytes, sizeof bytes) == 0);
  qx_json_free(parsed);
  qx_out_free(&out);
}

static bool is_utf8(const char* bytes, size_t length) {
  qx_log_text text = {(const uint8_t*)bytes, length};
  return qx_log_is_utf8(text);
}

static void test_utf8_is_checked_strictly(void) {
  CHECK(is_utf8("", 0));
  CHECK(is_utf8("a\0b", 3));
  CHECK(is_utf8("\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80", 9));
  CHECK(is_utf8("\xc3", 1) == false);
  CHECK(is_utf8("\xff", 1) == false);
  CHECK(is_utf8("\xc0\xaf", 2) == false);
  CHECK(is_utf8("\xe0\x80\xaf", 3) == false);
  CHECK(is_utf8("\xed\xa0\x80", 3) == false);
  CHECK(is_utf8("\xf4\x90\x80\x80", 4) == false);
  CHECK(is_utf8("\xf8\x88\x80\x80\x80", 5) == false);
  CHECK(is_utf8("\x80", 1) == false);
  CHECK(is_utf8("\xe2\x82", 2) == false);
}

static void test_an_id_is_block_dot_line_in_quotes(void) {
  qx_out out = {NULL, 0, 0};
  qx_log_id id = {12, 345};
  ft_err error = {""};
  CHECK(qx_log_append_id(&out, id, &error) == 0);
  CHECK(out.length == 8 && memcmp(out.bytes, "\"12.345\"", 8) == 0);
  qx_out_free(&out);
}

int main(void) {
  test_text_is_quoted_and_escaped();
  test_a_nul_byte_is_written_as_an_escape();
  test_the_body_has_no_quotes();
  test_every_byte_text_parses_back_to_itself();
  test_utf8_is_checked_strictly();
  test_an_id_is_block_dot_line_in_quotes();
  return TEST_DONE();
}
