/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_print_rules.h"
#include "test/ftest.h"

static int call_gives_exactly(const char* call, const char* input,
                              const char* want) {
  ft_err error;
  char* got = qx_print_rules(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

static int call_is_refused_with(const char* call, const char* input,
                                const char* why) {
  ft_err error;
  char* got = qx_print_rules(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static void test_detail_is_noise_reduction_on_or_off(void) {
  CHECK(call_gives_exactly("detail", "{\"on\":true}",
                           "{\"nr_sensor\":1,\"nr_chroma\":2}"));
  CHECK(call_gives_exactly("detail", "{\"on\":false}",
                           "{\"nr_sensor\":0,\"nr_chroma\":0}"));
  CHECK(
    call_gives_exactly("detail", "{}", "{\"nr_sensor\":0,\"nr_chroma\":0}"));
}

static void test_reset_is_no_clicks_with_noise_reduction_and_dust_removal_on(
  void) {
  CHECK(call_gives_exactly("reset", "{}",
                           "{\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],"
                           "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
                           "\"dust\":true}"));
}

static void test_name_is_trimmed_and_empty_when_it_is_the_auto_name(void) {
  CHECK(call_gives_exactly(
    "name", "{\"strip\":\"roll\",\"n\":3,\"typed\":\"  holiday \\t\"}",
    "{\"name\":\"holiday\",\"auto\":\"roll_frame03\"}"));
  CHECK(call_gives_exactly(
    "name", "{\"strip\":\"roll\",\"n\":3,\"typed\":\" roll_frame03\\u00a0\"}",
    "{\"name\":\"\",\"auto\":\"roll_frame03\"}"));
  CHECK(call_gives_exactly(
    "name", "{\"strip\":\"r\",\"n\":1,\"typed\":\"\\ufeff\u00e9\u3000\"}",
    "{\"name\":\"\u00e9\",\"auto\":\"r_frame01\"}"));
  CHECK(call_gives_exactly("name",
                           "{\"strip\":\"roll\",\"n\":12,\"typed\":\"   \"}",
                           "{\"name\":\"\",\"auto\":\"roll_frame12\"}"));
  CHECK(call_gives_exactly("name", "{\"strip\":\"r\",\"n\":123}",
                           "{\"name\":\"\",\"auto\":\"r_frame123\"}"));
}

static void test_names_are_the_auto_names_of_the_frames(void) {
  CHECK(call_gives_exactly("names", "{\"strip\":\"s\",\"frames\":[1,10,100]}",
                           "{\"auto\":[\"s_frame01\",\"s_frame10\","
                           "\"s_frame100\"]}"));
  CHECK(call_gives_exactly("names", "{\"strip\":\"s\"}", "{\"auto\":[]}"));
}

#define ADJUSTED "\"cmyd\":[1,0,0,-2],\"tone\":[0,5,0,0]}"
#define AT_RESET "\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0]}"

static void test_a_copy_goes_only_to_other_frames_not_adjusted_yet(void) {
  CHECK(call_gives_exactly(
    "copy",
    "{\"n\":2,\"frames\":[{\"n\":1," AT_RESET ",{\"n\":2," ADJUSTED
    ",{\"n\":3,\"cmyd\":[0,0,0,1],\"tone\":[0,0,0,0]}"
    ",{\"n\":4,\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,-1]}"
    ",{\"n\":5,\"cmyd\":[0,0,0,0]},{\"n\":13," AT_RESET "]}",
    "{\"to\":[1,5,13],\"left\":2,\"why\":\"\"}"));
}

static void test_a_copy_that_changes_nothing_says_why(void) {
  CHECK(call_gives_exactly(
    "copy",
    "{\"n\":2,\"frames\":[{\"n\":1," AT_RESET ",{\"n\":2," AT_RESET "]}",
    "{\"to\":[1],\"left\":0,\"why\":"
    "\"nothing to copy: this frame's sliders are all at 0\"}"));
  CHECK(call_gives_exactly("copy",
                           "{\"n\":2,\"frames\":[{\"n\":2," ADJUSTED "]}",
                           "{\"to\":[],\"left\":0,\"why\":"
                           "\"there is no other frame to copy to\"}"));
  CHECK(call_gives_exactly(
    "copy",
    "{\"n\":2,\"frames\":[{\"n\":1," ADJUSTED ",{\"n\":2," ADJUSTED "]}",
    "{\"to\":[],\"left\":1,\"why\":"
    "\"every other frame has its own colour or tone already\"}"));
}

static void test_an_unknown_call_or_bad_json_is_refused(void) {
  CHECK(call_is_refused_with("nothing", "{}", "no print rule nothing"));
  CHECK(call_is_refused_with("name", "{", ""));
}

int main(void) {
  test_detail_is_noise_reduction_on_or_off();
  test_reset_is_no_clicks_with_noise_reduction_and_dust_removal_on();
  test_name_is_trimmed_and_empty_when_it_is_the_auto_name();
  test_names_are_the_auto_names_of_the_frames();
  test_a_copy_goes_only_to_other_frames_not_adjusted_yet();
  test_a_copy_that_changes_nothing_says_why();
  test_an_unknown_call_or_bad_json_is_refused();
  return TEST_DONE();
}
