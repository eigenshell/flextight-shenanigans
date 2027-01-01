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

static void test_an_unknown_call_or_bad_json_is_refused(void) {
  CHECK(call_is_refused_with("nothing", "{}", "no print rule nothing"));
  CHECK(call_is_refused_with("name", "{", ""));
}

int main(void) {
  test_detail_is_noise_reduction_on_or_off();
  test_reset_is_no_clicks_with_noise_reduction_and_dust_removal_on();
  test_name_is_trimmed_and_empty_when_it_is_the_auto_name();
  test_names_are_the_auto_names_of_the_frames();
  test_an_unknown_call_or_bad_json_is_refused();
  return TEST_DONE();
}
