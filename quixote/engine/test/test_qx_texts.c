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

static void test_day_is_yyyymmdd_and_refuses_a_partial_clock(void) {
  ft_err error;
  CHECK(qx_texts_day(CLOCK, 6, &error) == 20260307);
  CHECK(qx_texts_day(CLOCK, 2, &error) == -1);
}

static void test_day_past_int32_max_is_refused(void) {
  ft_err error;
  const int32_t far[] = {300000, 1, 1, 0, 0, 0};
  CHECK(qx_texts_day(far, 6, &error) == -1);
}

static void test_edge_says_once_when_any_block_is_out(void) {
  ft_err error;
  char* text = NULL;
  const char* r =
    "{\"blocks\":[{\"block\":1,\"mm\":[5,10],\"spread\":3,"
    "\"verdict\":\"in\"},{\"block\":2,\"mm\":[10,12.5],"
    "\"at\":[1.5,2],\"spread\":12.25,\"verdict\":\"out\"},"
    "{\"block\":3,\"mm\":[15,20],\"spread\":0.05,"
    "\"verdict\":\"out\"}],\"low\":-0.04,\"high\":9.96}";
  CHECK(is_text_then_free(
    qx_texts_edge("frames 2, 3", r, strlen(r), &text, &error), &text,
    "{\"said\":[\"frames 2, 3: the edge looks softer than usual: focus may "
    "have drifted\"],\"marks\":[[1.5,2]]}"));
}

static void test_edge_without_blocks_out_says_nothing(void) {
  ft_err error;
  char* text = NULL;
  const char* none = "{\"blocks\":[],\"low\":null,\"high\":null}";
  CHECK(is_text_then_free(
    qx_texts_edge("preview", none, strlen(none), &text, &error), &text,
    "{\"said\":[],\"marks\":[]}"));
}

static int32_t resolution_of(const char* ppi, const char* mp, char** text) {
  char list[256];
  snprintf(list, sizeof list, "[{\"ppi\":%s,\"mp\":%s,\"dmax\":null}]", ppi,
           mp);
  ft_err error;
  return qx_texts_resolutions(list, strlen(list), "", text, &error);
}

static void test_to_fixed_takes_the_larger_tenth_on_a_tie_and_carries(void) {
  char* text = NULL;
  CHECK(
    contains_then_free(resolution_of("1", "12.25", &text), &text, " 12.3 MP"));
  CHECK(
    contains_then_free(resolution_of("1", "0.05", &text), &text, " 0.1 MP"));
  CHECK(
    contains_then_free(resolution_of("1", "-0.04", &text), &text, " -0.0 MP"));
  CHECK(
    contains_then_free(resolution_of("1", "9.96", &text), &text, " 10.0 MP"));
}

static void test_to_fixed_of_a_missing_number_is_refused(void) {
  char* text = NULL;
  CHECK(resolution_of("1", "null", &text) == -1);
}

static void test_numbers_are_written_as_js_string_writes_them(void) {
  char* text = NULL;
  CHECK(contains_then_free(resolution_of("0.000001", "1", &text), &text,
                           "<b>0.000001</b>"));
  CHECK(contains_then_free(resolution_of("1e21", "1", &text), &text,
                           "<b>1e+21</b>"));
  CHECK(contains_then_free(resolution_of("1e-7", "1", &text), &text,
                           "<b>1e-7</b>"));
  CHECK(contains_then_free(resolution_of("123456789012345680000", "1", &text),
                           &text, "<b>123456789012345680000</b>"));
}

static void test_minus_zero_is_written_0(void) {
  char* text = NULL;
  CHECK(contains_then_free(resolution_of("-0", "1", &text), &text, "<b>0</b>"));
}

static void test_a_missing_member_is_written_undefined(void) {
  ft_err error;
  char* text = NULL;
  const char* no_ppi = "[{\"mp\":1,\"dmax\":null}]";
  CHECK(contains_then_free(
    qx_texts_resolutions(no_ppi, strlen(no_ppi), "", &text, &error), &text,
    "<b>undefined</b>"));
}

static void test_to_fixed_from_1e21_writes_as_js_string_does(void) {
  char* text = NULL;
  CHECK(
    contains_then_free(resolution_of("1", "1e21", &text), &text, " 1e+21 MP"));
}

static void test_calibration_rule_b_map_far_from_the_model_when_warn(void) {
  ft_err error;
  char* text = NULL;
  const char* warn =
    "{\"bucket\":3200,\"results\":4,\"median\":-120,"
    "\"dof95\":42.5,\"warn\":1}";
  CHECK(is_text_then_free(
    qx_texts_calibration(warn, strlen(warn), false, &text, &error), &text,
    "focus has drifted: calibrate focus"));
}

static void test_calibration_rule_a_no_peak_inside_the_probe_reach(void) {
  ft_err error;
  char* text = NULL;
  const char* warn =
    "{\"bucket\":3200,\"results\":4,\"median\":-120,"
    "\"dof95\":42.5,\"warn\":1}";
  CHECK(is_text_then_free(
    qx_texts_calibration(warn, strlen(warn), true, &text, &error), &text,
    "focus is out of reach: calibrate focus"));
}

static void test_calibration_without_warn_says_nothing(void) {
  ft_err error;
  char* text = NULL;
  const char* calm =
    "{\"bucket\":3200,\"median\":0,\"dof95\":-2.5,"
    "\"warn\":0}";
  CHECK(is_text_then_free(
    qx_texts_calibration(calm, strlen(calm), false, &text, &error), &text, ""));
}

static void test_no_calibration_text_says_steps_or_dof95(void) {
  ft_err error;
  char* text = NULL;
  const char* warn =
    "{\"bucket\":3200,\"median\":-120,\"dof95\":42.5,\"warn\":1}";
  for(int reach = 0; reach < 2; reach++) {
    CHECK(qx_texts_calibration(warn, strlen(warn), reach, &text, &error) == 0);
    CHECK(strstr(text, "steps") == NULL &&
          strstr(text, "DOF") == NULL &&
          strstr(text, "-120") == NULL &&
          strstr(text, "3200") == NULL);
    free(text);
    text = NULL;
  }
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

static void test_focusmap_warning_the_last_that_applies_wins(void) {
  ft_err error;
  char* text = NULL;
  const char* none = "[]";
  const char* old = "[\"h1\",\"h2\"]";
  CHECK(is_text_then_free(
    qx_texts_focusmap_warning(NULL, none, 2, "null", 4, &text, &error), &text,
    ""));
  CHECK(is_text_then_free(
    qx_texts_focusmap_warning("line 3: bad", none, 2, "null", 4, &text, &error),
    &text,
    "the scanner's focus settings could not be read: the next scan "
    "rebuilds them"));
  CHECK(is_text_then_free(
    qx_texts_focusmap_warning(NULL, old, strlen(old), "null", 4, &text, &error),
    &text, ""));
  const char* missing = "{\"state\":\"missing\",\"records\":0}";
  CHECK(
    is_text_then_free(qx_texts_focusmap_warning(NULL, old, strlen(old), missing,
                                                strlen(missing), &text, &error),
                      &text, ""));
  const char* counted = "{\"state\":\"missing\",\"records\":2}";
  CHECK(
    is_text_then_free(qx_texts_focusmap_warning(NULL, none, 2, counted,
                                                strlen(counted), &text, &error),
                      &text, ""));
  const char* corrupt = "{\"state\":\"corrupt\"}";
  CHECK(
    is_text_then_free(qx_texts_focusmap_warning(NULL, none, 2, corrupt,
                                                strlen(corrupt), &text, &error),
                      &text,
                      "the scanner's focus settings were damaged: the next "
                      "scan rebuilds them"));
  const char* unsaved = "{\"state\":\"corrupt\",\"store_failed\":true}";
  CHECK(
    is_text_then_free(qx_texts_focusmap_warning(NULL, none, 2, unsaved,
                                                strlen(unsaved), &text, &error),
                      &text,
                      "the scanner could not save its focus settings: it "
                      "tries again after the next scan"));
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

static void test_resolutions_get_their_button_html_and_title(void) {
  ft_err error;
  char* text = NULL;
  const char* list =
    "[{\"ppi\":1730,\"mp\":12.3,\"px\":2452,\"dmax\":null},"
    "{\"ppi\":6300,\"mp\":0.25,\"px\":8929,\"dmax\":3.45,"
    "\"dmax_scale\":6300,\"dmax_taken\":\"2026-11-16\"}]";
  CHECK(is_text_then_free(
    qx_texts_resolutions(list, strlen(list), "", &text, &error), &text,
    "[{\"ppi\":1730,\"mp\":12.300000000000001,\"px\":2452,\"dmax\":null,"
    "\"html\":\"<b>1730</b><small>ppi \xc2\xb7 12.3 MP</small><small>Dmax: "
    "\xe2\x80\x94</small>\",\"title\":\"Dmax: not measured yet (a "
    "preview measures it)\"},{\"ppi\":6300,\"mp\":0.25,\"px\":8929,"
    "\"dmax\":3.4500000000000002,\"dmax_scale\":6300,\"dmax_taken\":"
    "\"2026-11-16\",\"html\":\"<b>6300</b><small>ppi \xc2\xb7 0.3 "
    "MP</small><small>Dmax 3.5</small>\",\"title\":\"Dmax measured "
    "2026-11-16 at 6300 optics\"}]"));
  const char* one = "[{\"ppi\":1220.5,\"mp\":1,\"dmax\":null}]";
  CHECK(is_text_then_free(
    qx_texts_resolutions(one, strlen(one), "no burst", &text, &error), &text,
    "[{\"ppi\":1220.5,\"mp\":1,\"dmax\":null,\"html\":\"<b>1220.5"
    "</b><small>ppi \xc2\xb7 1.0 MP</small><small>Dmax: \xe2\x80\x94"
    "</small>\",\"title\":\"Dmax: not measured yet\"}]"));
}

int main(void) {
  test_dng_description_names_given_words_in_fixed_order();
  test_dng_refuses_a_clock_not_of_6_fields_and_words_no_object();
  test_values_are_joined_as_js_string_concatenation_writes_them();
  test_day_is_yyyymmdd_and_refuses_a_partial_clock();
  test_day_past_int32_max_is_refused();
  test_edge_says_once_when_any_block_is_out();
  test_edge_without_blocks_out_says_nothing();
  test_to_fixed_takes_the_larger_tenth_on_a_tie_and_carries();
  test_to_fixed_of_a_missing_number_is_refused();
  test_numbers_are_written_as_js_string_writes_them();
  test_minus_zero_is_written_0();
  test_a_missing_member_is_written_undefined();
  test_to_fixed_from_1e21_writes_as_js_string_does();
  test_calibration_rule_b_map_far_from_the_model_when_warn();
  test_calibration_rule_a_no_peak_inside_the_probe_reach();
  test_calibration_without_warn_says_nothing();
  test_no_calibration_text_says_steps_or_dof95();
  test_redetect_says_the_user_frames_were_kept();
  test_redetect_without_user_frames_says_nothing();
  test_focusmap_warning_the_last_that_applies_wins();
  test_holder_code_is_not_after_a_word_character_and_not_empty();
  test_the_holder_is_its_own_word_not_the_holder_code();
  test_js_white_space_ends_the_holder_code_a_non_ascii_letter_not();
  test_js_white_space_is_ascii_and_the_unicode_space_list();
  test_resolutions_get_their_button_html_and_title();
  return TEST_DONE();
}
