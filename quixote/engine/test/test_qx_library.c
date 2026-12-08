/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_library.h"
#include "test/ftest.h"

static int state_is(const char* text, const char* state,
                    const char* why_starts_with, double schema) {
  char* got = qx_library_state(text, strlen(text));
  qx_json* value = got ? qx_json_parse(got, strlen(got), NULL) : NULL;
  const qx_json* said = qx_json_get(value, "why");
  int same =
    value != NULL &&
    qx_json_string_is(qx_json_get(value, "state"), state) &&
    said != NULL &&
    strncmp(said->string, why_starts_with, strlen(why_starts_with)) == 0 &&
    qx_json_get(value, "schema")->number == schema;
  if(same == 0) fprintf(stderr, "said %s\n", got);
  qx_json_free(value);
  free(got);
  return same;
}

static void test_format_and_schema_1_in_any_order_is_a_library(void) {
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": 1}",
                 "library", "", 1));
  CHECK(state_is("{\"schema\": 1.0, \"format\": \"flextight-library\"}",
                 "library", "", 1));
}

static void test_a_newer_schema_is_newer_and_says_which(void) {
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": 3}", "newer",
                 "made by a newer version of this page (library schema 3, "
                 "this page knows 2)",
                 3));
}

static int path_is(const char* text, const char* path, size_t path_length) {
  char* got = qx_library_state(text, strlen(text));
  qx_json* value = got ? qx_json_parse(got, strlen(got), NULL) : NULL;
  const qx_json* said = qx_json_get(value, "path");
  int same = said != NULL &&
             said->type == QX_JSON_STRING &&
             said->string_length == path_length &&
             memcmp(said->string, path, path_length) == 0;
  if(same == 0) fprintf(stderr, "said %s\n", got);
  qx_json_free(value);
  free(got);
  return same;
}

static void test_schema_2_may_say_the_full_path_of_the_library(void) {
  const char* with_path =
    "{\"format\": \"flextight-library\", \"schema\": 2, "
    "\"path\": \"/srv/scans\"}";
  CHECK(state_is(with_path, "library", "", 2));
  CHECK(path_is(with_path, "/srv/scans", 10));
  CHECK(
    path_is("{\"format\": \"flextight-library\", \"schema\": 2, "
            "\"path\": \"a\\u0000b\"}",
            "a\0b", 3));
}

static void test_no_path_says_an_empty_path(void) {
  CHECK(path_is("{\"format\": \"flextight-library\", \"schema\": 2}", "", 0));
  CHECK(path_is("{\"format\": \"flextight-library\", \"schema\": 1}", "", 0));
  CHECK(path_is("{", "", 0));
}

static void test_a_path_is_unknown_in_schema_1_and_must_be_text(void) {
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 1, "
             "\"path\": \"/x\"}",
             "broken", "library.json has an unknown key \"path\"", 0));
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 2, "
             "\"path\": 7}",
             "broken", "library.json has a path that is not text", 0));
}

static void test_broken_says_what_is_wrong_with_schema_0(void) {
  CHECK(state_is("{", "broken", "library.json is not JSON (", 0));
  CHECK(state_is("[]", "broken", "library.json is not a JSON object", 0));
  CHECK(state_is("{\"format\": \"other\", \"schema\": 1}", "broken",
                 "library.json has no \"format\": \"flextight-library\"", 0));
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 1, "
             "\"x\": 0}",
             "broken", "library.json has an unknown key \"x\"", 0));
}

static void test_the_unknown_key_named_is_the_first_in_object_keys_order(void) {
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 1, "
             "\"x\": 0, \"7\": 0}",
             "broken", "library.json has an unknown key \"7\"", 0));
}

static void test_a_schema_below_1_or_not_a_whole_number_is_broken(void) {
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": \"1\"}",
                 "broken", "library.json has no schema (a whole number from 1)",
                 0));
  CHECK(state_is("{\"format\": \"flextight-library\", \"schema\": 0}", "broken",
                 "library.json has no schema (a whole number from 1)", 0));
}

static void test_newer_is_said_before_an_unknown_key(void) {
  CHECK(
    state_is("{\"format\": \"flextight-library\", \"schema\": 3, "
             "\"x\": 0}",
             "newer", "made by a newer version", 3));
}

static void test_new_text_is_json_stringify_two_spaces_and_a_newline(void) {
  char* text = qx_library_new_text();
  CHECK(text != NULL &&
        strcmp(text,
               "{\n  \"format\": \"flextight-library\",\n  \"schema\": "
               "2\n}\n") == 0);
  CHECK(state_is(text, "library", "", QX_LIBRARY_SCHEMA));
  free(text);
}

int main(void) {
  test_format_and_schema_1_in_any_order_is_a_library();
  test_a_newer_schema_is_newer_and_says_which();
  test_schema_2_may_say_the_full_path_of_the_library();
  test_no_path_says_an_empty_path();
  test_a_path_is_unknown_in_schema_1_and_must_be_text();
  test_broken_says_what_is_wrong_with_schema_0();
  test_the_unknown_key_named_is_the_first_in_object_keys_order();
  test_a_schema_below_1_or_not_a_whole_number_is_broken();
  test_newer_is_said_before_an_unknown_key();
  test_new_text_is_json_stringify_two_spaces_and_a_newline();
  return TEST_DONE();
}
