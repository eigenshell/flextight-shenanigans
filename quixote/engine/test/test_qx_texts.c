/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_texts.h"
#include "test/ftest.h"

static const int32_t CLOCK[] = {2026, 3, 7, 9, 5, 0};

static int is_text_then_free(int32_t rc, char** result, const char* want) {
  char* text = *result;
  int same = rc == 0 && text != NULL && strcmp(text, want) == 0;
  if(same == 0) printf("  got: %s\n  want: %s\n", text ? text : "-", want);
  free(text);
  *result = NULL;
  return same;
}

static int contains_then_free(int32_t rc, char** result, const char* part) {
  char* text = *result;
  int found = rc == 0 && text != NULL && strstr(text, part) != NULL;
  if(found == 0)
    printf("  got: %s\n  want in it: %s\n", text ? text : "-", part);
  free(text);
  *result = NULL;
  return found;
}

static void test_dng_description_names_given_words_in_fixed_order(void) {
  ft_err error;
  char* text = NULL;
  const char* frame =
    "{\"frame\":12,\"emulsion\":\"portra400\",\"holder\":"
    "\"35mm\",\"ppi\":\"3200\",\"bin\":\"\",\"scan\":"
    "\"2026-03-07a\"}";
  CHECK(is_text_then_free(
    qx_texts_dng(frame, strlen(frame), CLOCK, 6, &text, &error), &text,
    "{\"description\":\"holder=35mm ppi=3200 bin= "
    "scan=2026-03-07a emulsion=portra400 frame=12\","
    "\"date\":\"2026:03:07 09:05:00\"}"));
  const char* preview =
    "{\"holder\":\"\",\"scan\":\"s\",\"emulsion\":\"e\","
    "\"preview\":\"strip\"}";
  CHECK(is_text_then_free(
    qx_texts_dng(preview, strlen(preview), CLOCK, 6, &text, &error), &text,
    "{\"description\":\"holder= scan=s emulsion=e preview=strip\","
    "\"date\":\"2026:03:07 09:05:00\"}"));
}

static void test_dng_refuses_a_clock_not_of_6_fields_and_words_no_object(void) {
  ft_err error;
  char* text = NULL;
  const char* preview = "{\"preview\":\"strip\"}";
  CHECK(qx_texts_dng(preview, strlen(preview), CLOCK, 5, &text, &error) == -1);
  CHECK(qx_texts_dng("[]", 2, CLOCK, 6, &text, &error) == -1);
}

static void test_values_are_joined_as_js_string_concatenation_writes_them(
  void) {
  ft_err error;
  char* text = NULL;
  const char* words =
    "{\"holder\":null,\"ppi\":true,\"bin\":[1,null,2],\"scan\":{}}";
  CHECK(contains_then_free(
    qx_texts_dng(words, strlen(words), CLOCK, 6, &text, &error), &text,
    "\"holder=null ppi=true bin=1,,2 scan=[object Object]\""));
}

static void test_redetect_says_the_user_frames_were_kept(void) {
  ft_err error;
  char* text = NULL;
  const char* shifted = "{\"n\":[4],\"shift\":[1.25,-0.75],\"text\":\"\"}";
  CHECK(is_text_then_free(
    qx_texts_redetect(shifted, strlen(shifted), &text, &error), &text,
    "your frames were kept"));
  const char* kept = "{\"n\":[4],\"shift\":null}";
  CHECK(is_text_then_free(qx_texts_redetect(kept, strlen(kept), &text, &error),
                          &text, "your frames were kept"));
}

static void test_redetect_without_user_frames_says_nothing(void) {
  ft_err error;
  char* text = NULL;
  const char* none = "{\"n\":[],\"shift\":null}";
  CHECK(is_text_then_free(qx_texts_redetect(none, strlen(none), &text, &error),
                          &text, ""));
}

static int finds_holder_code(const char* end, const char* want_or_empty) {
  size_t start = 0;
  size_t length = 0;
  if(qx_texts_find_holder_code(end, strlen(end), &start, &length) == false)
    return want_or_empty[0] == 0;
  return strlen(want_or_empty) == length &&
         memcmp(end + start, want_or_empty, length) == 0;
}

static void test_holder_code_is_not_after_a_word_character_and_not_empty(void) {
  CHECK(finds_holder_code("END ok holder_code=12ab lines=3", "12ab"));
  CHECK(finds_holder_code("holder_code=none", "none"));
  CHECK(finds_holder_code("END xholder_code=1 holder_code=2", "2"));
  CHECK(finds_holder_code("END holder_code= holder_code=7\n", "7"));
  CHECK(finds_holder_code("END -holder_code=5", "5"));
  CHECK(finds_holder_code("END holder_code=", ""));
  CHECK(finds_holder_code("END", ""));
}

static bool finds_holder(const char* end, const char* want_or_empty) {
  size_t start = 0;
  size_t length = 0;
  if(qx_texts_find_holder(end, strlen(end), &start, &length) == false)
    return want_or_empty[0] == 0;
  return strlen(want_or_empty) == length &&
         memcmp(end + start, want_or_empty, length) == 0;
}

static void test_the_holder_is_its_own_word_not_the_holder_code(void) {
  CHECK(finds_holder("crop=0 kept=9 wanted=9 holder_code=770B holder=3x6x6",
                     "3x6x6"));
  CHECK(finds_holder("crop=0 kept=9 wanted=9 holder_code=770C", ""));
  CHECK(finds_holder("END xholder=1 holder=2", "2"));
  CHECK(finds_holder("END holder=", ""));
}

static void test_js_white_space_ends_the_holder_code_a_non_ascii_letter_not(
  void) {
  CHECK(finds_holder_code("holder_code=ab\xc2\xa0x", "ab"));
  CHECK(finds_holder_code("holder_code=a\xc3\xa9 x", "a\xc3\xa9"));
  CHECK(finds_holder_code("holder_code=a\xe2\x80\xa8x", "a"));
  CHECK(finds_holder_code("holder_code=a\xe2\x80\x8bx", "a\xe2\x80\x8bx"));
}

static void test_js_white_space_is_ascii_and_the_unicode_space_list(void) {
  static const char* const SPACES[] = {
    "\t",           "\n",           "\v",
    "\f",           "\r",           " ",
    "\xc2\xa0",     "\xe1\x9a\x80", "\xe2\x80\x80",
    "\xe2\x80\x8a", "\xe2\x80\xa8", "\xe2\x80\xa9",
    "\xe2\x80\xaf", "\xe2\x81\x9f", "\xe3\x80\x80",
    "\xef\xbb\xbf"};
  for(size_t i = 0; i < sizeof SPACES / sizeof SPACES[0]; i++) {
    char end[32];
    snprintf(end, sizeof end, "holder_code=a%sx", SPACES[i]);
    CHECK(finds_holder_code(end, "a"));
  }
}

int main(void) {
  test_dng_description_names_given_words_in_fixed_order();
  test_dng_refuses_a_clock_not_of_6_fields_and_words_no_object();
  test_values_are_joined_as_js_string_concatenation_writes_them();
  test_redetect_says_the_user_frames_were_kept();
  test_redetect_without_user_frames_says_nothing();
  test_holder_code_is_not_after_a_word_character_and_not_empty();
  test_the_holder_is_its_own_word_not_the_holder_code();
  test_js_white_space_ends_the_holder_code_a_non_ascii_letter_not();
  test_js_white_space_is_ascii_and_the_unicode_space_list();
  return TEST_DONE();
}
