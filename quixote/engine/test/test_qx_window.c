/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_window.h"
#include "test/ftest.h"

static int call_gives_exactly(const char* call, const char* input,
                              const char* want) {
  ft_err error;
  char* got = qx_window(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

static int call_is_refused_with(const char* call, const char* input,
                                const char* why) {
  ft_err error;
  char* got = qx_window(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static int32_t frames_of(const char* name, uint32_t frames[]) {
  return qx_window_frames_of_name(name, strlen(name), frames);
}

static void test_a_window_name_gives_its_frames(void) {
  uint32_t frames[QX_WINDOW_FRAMES_MAX];
  CHECK(frames_of("w01_h0123abcd", frames) == 1 && frames[0] == 1);
  CHECK(frames_of("w03.04.12_hdeadbeef", frames) == 3);
  CHECK(frames[0] == 3 && frames[1] == 4 && frames[2] == 12);
  CHECK(frames_of("w07_h0123abcd_g2", frames) == 1 && frames[0] == 7);
  CHECK(frames_of("w07_h0123abcd_g12", frames) == 1);
}

static void test_other_names_are_no_window(void) {
  uint32_t frames[QX_WINDOW_FRAMES_MAX];
  const char* names[] = {"strip",           "w1_h0123abcd",
                         "w01_h0123abc",    "w01_h0123ABCD",
                         "w01_h0123abcd_g", "w01_h0123abcd_x2",
                         "w01.h0123abcd",   "w01._h0123abcd",
                         "w01_h0123abcd2",  ""};
  for(size_t index = 0; index < sizeof names / sizeof *names; index++) {
    CHECK(frames_of(names[index], frames) == QX_WINDOW_NOT_A_WINDOW_NAME);
  }
}

static void test_frames_call_answers_null_for_no_window(void) {
  CHECK(call_gives_exactly("frames", "{\"name\":\"w02.05_h00000000\"}",
                           "{\"frames\":[2,5]}"));
  CHECK(
    call_gives_exactly("frames", "{\"name\":\"strip\"}", "{\"frames\":null}"));
  CHECK(call_gives_exactly("frames", "{}", "{\"frames\":null}"));
}

static const char* PROBED_WINDOW_BODY =
  "\"body\":{\"window\":{\"x\":100,\"y\":2500,\"w\":36000,\"h\":24000,"
  "\"ppi\":3200,\"bin\":1},\"focus\":{\"sweep\":[1,2],"
  "\"crop\":{\"x\":200,\"y\":3000,\"w\":5000,\"h\":800}}}";

static void test_follow_says_what_a_window_task_is_followed_with(void) {
  char input[1024];
  snprintf(input, sizeof input,
           "{\"task\":{\"name\":\"w01.02_h0123abcd\",\"kind\":\"scan\","
           "\"srv\":\"running\",\"bucket\":12,\"src\":\"probe\",%s}}",
           PROBED_WINDOW_BODY);
  CHECK(
    call_gives_exactly("follow", input,
                       "{\"frames\":[1,2],"
                       "\"edge\":{\"bucket\":12,\"along_mm\":2.5},"
                       "\"probe_band\":[3200,1,100,2500,200,3000,5000,800]}"));
}

static void test_follow_skips_the_checks_of_a_done_or_offset_task(void) {
  char input[1024];
  snprintf(input, sizeof input,
           "{\"task\":{\"name\":\"w01_h0123abcd\",\"kind\":\"scan\","
           "\"srv\":\"done\",\"bucket\":12,\"src\":\"probe\",%s}}",
           PROBED_WINDOW_BODY);
  CHECK(call_gives_exactly(
    "follow", input, "{\"frames\":[1],\"edge\":null,\"probe_band\":null}"));
  snprintf(input, sizeof input,
           "{\"task\":{\"name\":\"w01_h0123abcd\",\"kind\":\"scan\","
           "\"srv\":\"queued\",\"bucket\":0,\"src\":\"offset\",%s}}",
           PROBED_WINDOW_BODY);
  CHECK(call_gives_exactly(
    "follow", input, "{\"frames\":[1],\"edge\":null,\"probe_band\":null}"));
  CHECK(call_gives_exactly(
    "follow",
    "{\"task\":{\"name\":\"strip\",\"kind\":\"preview\",\"srv\":\"running\"}}",
    "{\"frames\":null,\"edge\":null,\"probe_band\":null}"));
}

static void test_band_scores_only_a_band_inside_the_window(void) {
  CHECK(call_gives_exactly(
    "band", "{\"band\":{\"x0\":10,\"nx\":200},\"px\":100,\"bytes\":9600}",
    "{\"region\":{\"x0\":10,\"nx\":90}}"));
  CHECK(call_gives_exactly(
    "band", "{\"band\":{\"x0\":10,\"nx\":20},\"px\":100,\"bytes\":9600}",
    "{\"region\":{\"x0\":10,\"nx\":20}}"));
  CHECK(call_gives_exactly(
    "band", "{\"band\":{\"x0\":10,\"nx\":20},\"px\":100,\"bytes\":9000}",
    "{\"region\":null}"));
  CHECK(call_gives_exactly(
    "band", "{\"band\":{\"x0\":100,\"nx\":20},\"px\":100,\"bytes\":9600}",
    "{\"region\":null}"));
  CHECK(call_gives_exactly("band", "{\"band\":null,\"px\":100,\"bytes\":9600}",
                           "{\"region\":null}"));
  CHECK(call_gives_exactly(
    "band", "{\"band\":{\"x0\":0,\"nx\":20},\"px\":0,\"bytes\":9600}",
    "{\"region\":null}"));
}

static void test_planned_finds_the_window_by_its_frames_not_its_hash(void) {
  const char* tasks =
    "\"tasks\":[{\"name\":\"w01_h11111111\",\"task\":{\"frames\":[1]},"
    "\"keys\":\"a\"},{\"name\":\"w02.03_h22222222\",\"task\":{\"frames\":[2,3]"
    "},\"keys\":\"b\"}]";
  char input[512];
  snprintf(input, sizeof input, "{\"name\":\"w02.03_h99999999_g1\",%s}", tasks);
  CHECK(call_gives_exactly(
    "planned", input,
    "{\"planned\":{\"name\":\"w02.03_h22222222\",\"task\":{\"frames\":[2,3]},"
    "\"keys\":\"b\"},\"same_name\":false}"));
  snprintf(input, sizeof input, "{\"name\":\"w01_h11111111\",%s}", tasks);
  CHECK(call_gives_exactly("planned", input,
                           "{\"planned\":{\"name\":\"w01_h11111111\","
                           "\"task\":{\"frames\":[1]},\"keys\":\"a\"},"
                           "\"same_name\":true}"));
  snprintf(input, sizeof input, "{\"name\":\"w02_h11111111\",%s}", tasks);
  CHECK(call_gives_exactly("planned", input,
                           "{\"planned\":null,\"same_name\":false}"));
  CHECK(call_is_refused_with("planned", "{\"name\":\"strip\",\"tasks\":[]}",
                             "window: a name that is no window's"));
}

static void test_found_peak_is_what_the_focus_map_records(void) {
  const char* task =
    "{\"bucket\":7,\"scan\":-40,\"found\":{\"peak\":-25.5,"
    "\"crops\":5,\"width\":null,\"top\":0.8}}";
  qx_focus_peak_result peak;
  ft_err error;
  CHECK(qx_window_read_found_peak(task, strlen(task), 20261209, &peak,
                                  &error) == 0);
  CHECK(peak.bucket == 7 && peak.crop_count == 5);
  CHECK(peak.offset_steps == -25.5 && peak.miss_steps == 14.5);
  CHECK(peak.width_per_model == 0 && peak.top == 0.8);
  CHECK(peak.date_yyyymmdd == 20261209);
  const char* none = "{\"bucket\":7,\"scan\":-40}";
  CHECK(qx_window_read_found_peak(none, strlen(none), 1, &peak, &error) != 0);
}

static void test_an_unknown_call_or_bad_json_is_refused(void) {
  CHECK(call_is_refused_with("nothing", "{}", "no window call nothing"));
  CHECK(call_is_refused_with("frames", "{", ""));
}

int main(void) {
  test_a_window_name_gives_its_frames();
  test_other_names_are_no_window();
  test_frames_call_answers_null_for_no_window();
  test_follow_says_what_a_window_task_is_followed_with();
  test_follow_skips_the_checks_of_a_done_or_offset_task();
  test_band_scores_only_a_band_inside_the_window();
  test_planned_finds_the_window_by_its_frames_not_its_hash();
  test_found_peak_is_what_the_focus_map_records();
  test_an_unknown_call_or_bad_json_is_refused();
  return TEST_DONE();
}
