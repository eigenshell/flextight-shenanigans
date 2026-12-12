/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "test/ftest.h"

static qx_json* parse(const char* nul_terminated_text) {
  return qx_json_parse(nul_terminated_text, strlen(nul_terminated_text), NULL);
}

static int round_trips_as(const char* text, const char* want) {
  qx_json* value = parse(text);
  if(value == NULL) return 0;
  char* written = qx_json_to_text(value);
  int same = written != NULL && strcmp(written, want) == 0;
  if(same == 0) fprintf(stderr, "wrote %s, want %s\n", written, want);
  free(written);
  qx_json_free(value);
  return same;
}

static int refused_with_message_starting(const char* text, const char* want) {
  ft_err error;
  qx_json* value = qx_json_parse(text, strlen(text), &error);
  if(value != NULL) {
    qx_json_free(value);
    return 0;
  }
  int same = strncmp(error.message, want, strlen(want)) == 0;
  if(same == 0) fprintf(stderr, "said %s, want %s\n", error.message, want);
  return same;
}

static int writes_js_whole_as(double number, const char* want) {
  char text[64];
  ft_text_buffer buffer = {text, sizeof text, 0};
  qx_json_write_js_whole(number, &buffer);
  int same = strcmp(text, want) == 0;
  if(same == 0) fprintf(stderr, "wrote %s, want %s\n", text, want);
  return same;
}

static void test_reads_every_type_of_value(void) {
  qx_json* value =
    parse(" {\"a\": [1, -2.5, 1e3, true, false, null], \"b\": \"x\"} ");
  CHECK(value != NULL && value->type == QX_JSON_OBJECT && value->count == 2);
  const qx_json* a = qx_json_get(value, "a");
  CHECK(a->type == QX_JSON_ARRAY && a->count == 6);
  CHECK(a->first->number == 1 && a->first->next->number == -2.5);
  CHECK(a->first->next->next->number == 1000);
  CHECK(a->last->type == QX_JSON_NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "b"), "x"));
  CHECK(qx_json_get(value, "c") == NULL);
  CHECK(qx_json_is_object(value) && qx_json_is_object(a) == false);
  qx_json_free(value);
}

static void test_past_the_double_range_is_infinite_and_written_as_null(void) {
  qx_json* value = parse("1e400");
  CHECK(value != NULL && isinf(value->number));
  qx_json_free(value);
  CHECK(round_trips_as("[1e400]", "[null]"));
}

static void test_numbers_are_written_with_17_digits_not_the_shortest(void) {
  CHECK(round_trips_as("[-0,0.1,1730,1.0]", "[-0,0.10000000000000001,1730,1]"));
}

static void test_escapes_and_a_surrogate_pair_decode_to_utf8(void) {
  qx_json* value = parse("\"a\\\"b\\\\c\\/\\n\\u00e9\\ud83d\\ude00\"");
  CHECK(value != NULL && value->type == QX_JSON_STRING);
  CHECK(strcmp(value->string, "a\"b\\c/\n\xc3\xa9\xf0\x9f\x98\x80") == 0);
  qx_json_free(value);
}

static void test_a_nul_inside_a_string_counts_in_string_length(void) {
  qx_json* value = parse("\"a\\u0000b\"");
  CHECK(value != NULL && value->string_length == 3 && value->string[1] == 0);
  qx_json_free(value);
}

static void test_writer_escapes_controls_and_keeps_a_lone_surrogate(void) {
  CHECK(round_trips_as("\"\\u0001\\t\\ud800x\\u00e9\"",
                       "\"\\u0001\\t\\ud800x\xc3\xa9\""));
  CHECK(round_trips_as("\"\\\"\\\\\\b\\f\\n\\r\"", "\"\\\"\\\\\\b\\f\\n\\r\""));
}

static void test_a_high_surrogate_before_a_non_low_escape_stays_lone(void) {
  qx_json* value = parse("\"\\ud800\\u0041\"");
  CHECK(value != NULL && value->string_length == 4);
  CHECK(memcmp(value->string,
               "\xed\xa0\x80"
               "A",
               4) == 0);
  qx_json_free(value);
}

static void test_a_key_given_twice_keeps_its_first_place_and_last_value(void) {
  CHECK(round_trips_as("{\"a\":1,\"b\":2,\"a\":3}", "{\"a\":3,\"b\":2}"));
}

static void test_set_keeps_an_old_keys_place_and_puts_a_new_key_last(void) {
  qx_json* value = parse("{\"a\":1,\"b\":{\"c\":[1,2]}}");
  CHECK(value != NULL);
  CHECK(qx_json_set(value, "a", qx_json_new_bool(true)) == 0);
  CHECK(qx_json_set(value, "z", qx_json_new_null()) == 0);
  CHECK(qx_json_set(value, "d", qx_json_new_copy(qx_json_get(value, "b"))) ==
        0);
  qx_json_remove(value, "b");
  qx_json_remove(value, "nothing");
  char* text = qx_json_to_text(value);
  CHECK(text != NULL &&
        strcmp(text, "{\"a\":true,\"z\":null,\"d\":{\"c\":[1,2]}}") == 0);
  free(text);
  CHECK(value->count == 3);
  qx_json_remove(value, "d");
  CHECK(value->last == qx_json_get(value, "z"));
  qx_json_free(value);
}

static void test_rename_keeps_the_place_and_drops_a_clashing_key(void) {
  qx_json* value = parse("{\"a\":1,\"b\":2,\"c\":3}");
  CHECK(value != NULL);
  CHECK(qx_json_rename_in_place(value, "a", "c") == 0);
  CHECK(qx_json_rename_in_place(value, "nothing", "d") == 0);
  CHECK(qx_json_rename_in_place(NULL, "a", "d") == 0);
  char* text = qx_json_to_text(value);
  CHECK(text != NULL && strcmp(text, "{\"c\":1,\"b\":2}") == 0);
  free(text);
  CHECK(value->count == 2 && value->last == qx_json_get(value, "b"));
  qx_json_free(value);
}

static void test_set_on_a_non_object_is_refused_and_frees_the_value(void) {
  qx_json* value = parse("{\"a\":1}");
  CHECK(qx_json_set(qx_json_get(value, "a"), "x", qx_json_new_null()) == -1);
  qx_json_free(value);
}

static void test_get_on_a_non_object_is_null(void) {
  qx_json* value = parse("[1]");
  CHECK(qx_json_get(value, "0") == NULL);
  CHECK(qx_json_is_object(value) == false);
  CHECK(qx_json_is_object(NULL) == false);
  qx_json_free(value);
}

static void test_freeing_null_does_nothing(void) {
  qx_json_free(NULL);
  CHECK(1);
}

static void test_refusal_says_what_came_at_which_byte(void) {
  CHECK(
    refused_with_message_starting("", "unexpected end of the text at byte 0"));
  CHECK(
    refused_with_message_starting("{\"a\":1,}", "unexpected '}' at byte 7"));
  CHECK(refused_with_message_starting("[1 2]", "unexpected '2' at byte 3"));
  CHECK(refused_with_message_starting("01", "unexpected '1' at byte 1"));
  CHECK(refused_with_message_starting("1.",
                                      "unexpected end of the text at byte 2"));
  CHECK(refused_with_message_starting("\"a\nb\"",
                                      "unexpected byte 0x0a at byte 2"));
  CHECK(refused_with_message_starting("\"\\x\"", "unexpected 'x' at byte 2"));
  CHECK(refused_with_message_starting("\"\\u12\"", "unexpected"));
  CHECK(refused_with_message_starting("tru", "unexpected 't' at byte 0"));
  CHECK(refused_with_message_starting("{} x", "unexpected 'x' at byte 3"));
  CHECK(refused_with_message_starting("{'a':1}", "unexpected ''' at byte 1"));
}

static void test_nesting_deeper_than_256_is_refused(void) {
  char deep[600];
  memset(deep, '[', sizeof deep - 1);
  deep[sizeof deep - 1] = '\0';
  CHECK(refused_with_message_starting(deep, "nested deeper than 256"));
}

static void test_a_number_text_of_400_bytes_is_refused(void) {
  char number[401];
  memset(number, '0', sizeof number - 1);
  number[0] = '1';
  number[sizeof number - 1] = '\0';
  CHECK(refused_with_message_starting(number,
                                      "a number of 400 characters at byte 0"));
  number[sizeof number - 2] = '\0';
  qx_json* value = parse(number);
  CHECK(value != NULL);
  qx_json_free(value);
}

static void test_index_keys_are_plain_whole_numbers_up_to_2_pow_32_minus_2(
  void) {
  qx_json* value = parse(
    "{\"0\":1,\"17\":1,\"4294967294\":1,\"017\":1,"
    "\"-1\":1,\"4294967295\":1,\"\":1,\"a\":1}");
  CHECK(value != NULL);
  const qx_json* member = value->first;
  double index = -1;
  CHECK(qx_json_is_index_key(member, &index) && index == 0);
  member = member->next;
  CHECK(qx_json_is_index_key(member, &index) && index == 17);
  member = member->next;
  CHECK(qx_json_is_index_key(member, &index) && index == 4294967294.0);
  for(member = member->next; member != NULL; member = member->next)
    CHECK(qx_json_is_index_key(member, &index) == false);
  qx_json_free(value);
}

static void test_js_whole_numbers_get_an_exponent_from_1e21(void) {
  CHECK(writes_js_whole_as(123, "123"));
  CHECK(writes_js_whole_as(1e20, "100000000000000000000"));
  CHECK(writes_js_whole_as(1e21, "1e+21"));
  CHECK(writes_js_whole_as(-1e21, "-1e+21"));
}

static void test_a_copy_of_nothing_is_nothing(void) {
  CHECK(qx_json_new_copy(NULL) == NULL);
}

int main(void) {
  test_reads_every_type_of_value();
  test_a_copy_of_nothing_is_nothing();
  test_past_the_double_range_is_infinite_and_written_as_null();
  test_numbers_are_written_with_17_digits_not_the_shortest();
  test_escapes_and_a_surrogate_pair_decode_to_utf8();
  test_a_nul_inside_a_string_counts_in_string_length();
  test_writer_escapes_controls_and_keeps_a_lone_surrogate();
  test_a_high_surrogate_before_a_non_low_escape_stays_lone();
  test_a_key_given_twice_keeps_its_first_place_and_last_value();
  test_set_keeps_an_old_keys_place_and_puts_a_new_key_last();
  test_rename_keeps_the_place_and_drops_a_clashing_key();
  test_set_on_a_non_object_is_refused_and_frees_the_value();
  test_get_on_a_non_object_is_null();
  test_freeing_null_does_nothing();
  test_refusal_says_what_came_at_which_byte();
  test_nesting_deeper_than_256_is_refused();
  test_a_number_text_of_400_bytes_is_refused();
  test_index_keys_are_plain_whole_numbers_up_to_2_pow_32_minus_2();
  test_js_whole_numbers_get_an_exponent_from_1e21();
  return TEST_DONE();
}
