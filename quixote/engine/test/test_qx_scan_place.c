/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_scan_place.h"
#include "test/ftest.h"

typedef int32_t place_call(const qx_json* in, ft_text_buffer* out,
                           ft_err* error);

typedef struct place_run {
  place_call* call;
  const qx_json* in;
} place_run;

static int32_t write_run(const void* context, ft_text_buffer* out,
                         ft_err* error) {
  const place_run* place = context;
  return place->call(place->in, out, error);
}

static char* run(place_call* call, const char* input, ft_err* error) {
  memset(error, 0, sizeof *error);
  qx_json* in = qx_json_parse(input, strlen(input), error);
  if(in == NULL) return NULL;
  place_run place = {call, in};
  char* text = qx_write_into_new_text(write_run, &place, error);
  qx_json_free(in);
  return text;
}

static int gives(place_call* call, const char* input, const char* want) {
  ft_err error;
  char* got = run(call, input, &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", input, got ? got : error.message);
  free(got);
  return same;
}

static int is_refused(place_call* call, const char* input) {
  ft_err error;
  char* got = run(call, input, &error);
  int refused = got == NULL && error.message[0] != 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", input, got ? got : "-");
  free(got);
  return refused;
}

static int next_and_first_frame_are(const char* names, int next, int first) {
  char input[512];
  char want[96];
  snprintf(input, sizeof input, "{\"folder\":\"F\",\"names\":[%s]}", names);
  char* got = NULL;
  ft_err error;
  got = run(qx_scan_place_write_next, input, &error);
  char want_preview[32];
  snprintf(want_preview, sizeof want_preview, "\"preview\":%d,", next);
  int next_is_right = got != NULL && strstr(got, want_preview) != NULL;
  if(!next_is_right) fprintf(stderr, "next of %s gave %s\n", names, got);
  free(got);
  snprintf(input, sizeof input, "{\"preview\":%d,\"names\":[%s],\"frames\":[]}",
           next, names);
  snprintf(want, sizeof want, "{\"first_frame\":%d}", first);
  return next_is_right && gives(qx_scan_place_write_first_frame, input, want);
}

static void test_next_and_first_frame_per_folder(void) {
  CHECK(next_and_first_frame_are("", 1, 1));
  CHECK(next_and_first_frame_are(
    "\"scan.json\",\"raw/01.dng\",\"raw/02.dng\",\"raw/03.dng\","
    "\"raw/04.dng\",\"raw/05.dng\",\"raw/06.dng\",\"raw/strip.dng\"",
    2, 7));
  CHECK(next_and_first_frame_are(
    "\"scan.json\",\"raw/01.dng\",\"raw/01_2.dng\",\"out/02-2.jpg\"", 2, 3));
  CHECK(next_and_first_frame_are(
    "\"preview1.json\",\"raw/1_01.dng\",\"raw/1_12.dng\"", 2, 13));
  CHECK(next_and_first_frame_are("\"preview1.json\",\"raw/2_13.dng\"", 3, 14));
  CHECK(next_and_first_frame_are("\"preview1.json\",\"preview3.json\"", 4, 1));
  CHECK(
    next_and_first_frame_are("\"preview1.json\",\"raw/1_100.dng\"", 2, 101));
  CHECK(next_and_first_frame_are(
    "\"preview01.json\",\"previewx.json\",\"notes.txt\"", 1, 1));
}

static void test_next_always_answers_the_new_layout(void) {
  CHECK(gives(qx_scan_place_write_next, "{\"folder\":\"F\",\"names\":[]}",
              "{\"id\":\"F.preview1\",\"folder\":\"F\",\"record\":"
              "\"preview1.json\",\"preview\":1,\"prefix\":\"1_\","
              "\"preview_file\":\"preview1.dng\"}"));
  CHECK(gives(qx_scan_place_write_next,
              "{\"folder\":\"F\",\"names\":[\"scan.json\"]}",
              "{\"id\":\"F.preview2\",\"folder\":\"F\",\"record\":"
              "\"preview2.json\",\"preview\":2,\"prefix\":\"2_\","
              "\"preview_file\":\"preview2.dng\"}"));
}

static void test_files_of_a_lost_old_record_are_not_reused(void) {
  CHECK(next_and_first_frame_are("\"raw/strip.dng\"", 2, 1));
  CHECK(next_and_first_frame_are("\"raw/preview.dng\"", 2, 1));
  CHECK(next_and_first_frame_are("\"out/thumbs/strip.dng\"", 2, 1));
  CHECK(next_and_first_frame_are("\"preview.dng\"", 2, 1));
  CHECK(next_and_first_frame_are("\"strip.dng\"", 2, 1));
}

static void test_first_frame_counts_the_given_frames(void) {
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":2,\"names\":[\"raw/1_01.dng\"],\"frames\":[1,12]}",
              "{\"first_frame\":13}"));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":2,\"names\":[\"raw/2_13.dng\"],\"frames\":[]}",
              "{\"first_frame\":1}"));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":3,\"names\":[\"out/thumbs/2_05-1.jpg\",\"raw/02_3"
              ".dng\"],\"frames\":[\"x\",-4,2.5,null]}",
              "{\"first_frame\":6}"));
  CHECK(is_refused(qx_scan_place_write_first_frame, "{\"names\":[]}"));
  CHECK(is_refused(qx_scan_place_write_first_frame, "{\"preview\":0}"));
  CHECK(is_refused(qx_scan_place_write_first_frame, "{\"preview\":\"2\"}"));
}

static void test_file_names_read_as_old_or_new(void) {
  CHECK(next_and_first_frame_are("\"raw/12_3.dng\"", 2, 13));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":2,\"names\":[\"raw/12_3.dng\"],\"frames\":[]}",
              "{\"first_frame\":13}"));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":11,\"names\":[\"raw/10_07.dng\",\"out/thumbs/"
              "10_08-1.jpg\"],\"frames\":[]}",
              "{\"first_frame\":9}"));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":2,\"names\":[\"raw/01_23.dng\"],\"frames\":[]}",
              "{\"first_frame\":2}"));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":2,\"names\":[\"raw/100.dng\",\"raw/7.dng\","
              "\"raw/1_1.dng\",\"raw/0_01.dng\",\"raw/00.dng\",\"raw/01x.dng\","
              "\"raw/sub/01.dng\",\"01.dng\"],\"frames\":[]}",
              "{\"first_frame\":101}"));
  CHECK(
    next_and_first_frame_are("\"preview2.dng\",\"raw/preview4.dng\"", 5, 1));
  CHECK(next_and_first_frame_are(
    "\"raw/preview1.dng\",\"raw/preview1_002.dng\",\"raw/preview_003.dng\","
    "\"raw/preview9_002.dng\"",
    2, 1));
}

static void test_huge_numbers_are_ignored(void) {
  CHECK(next_and_first_frame_are(
    "\"preview99999999999999999999.json\",\"raw/1_99999999999999999999.dng\","
    "\"raw/99999999999999999999_01.dng\",\"raw/0000000000000000000000001_"
    "7.dng\"",
    2, 2));
  CHECK(next_and_first_frame_are("\"preview999999999.json\"", 1000000000, 1));
  CHECK(gives(qx_scan_place_write_first_frame,
              "{\"preview\":2,\"names\":[\"raw/1_999999999.dng\"],\"frames\":"
              "[1e300,1000000000,999999999]}",
              "{\"first_frame\":1000000000}"));
  CHECK(gives(qx_scan_place_write_place, "{\"id\":\"F.preview99999999999\"}",
              "{\"id\":\"F.preview99999999999\",\"folder\":\"F.preview"
              "99999999999\",\"record\":\"scan.json\",\"preview\":1,"
              "\"prefix\":\"\",\"preview_file\":\"preview.dng\"}"));
}

static void test_place_ids(void) {
  CHECK(gives(qx_scan_place_write_place, "{\"id\":\"F.preview1\"}",
              "{\"id\":\"F.preview1\",\"folder\":\"F\",\"record\":"
              "\"preview1.json\",\"preview\":1,\"prefix\":\"1_\","
              "\"preview_file\":\"preview1.dng\"}"));
  CHECK(gives(qx_scan_place_write_place, "{\"id\":\"F.preview02\"}",
              "{\"id\":\"F.preview02\",\"folder\":\"F.preview02\",\"record\":"
              "\"scan.json\",\"preview\":1,\"prefix\":\"\",\"preview_file\":"
              "\"preview.dng\"}"));
  CHECK(gives(qx_scan_place_write_place, "{\"id\":\".preview2\"}",
              "{\"id\":\".preview2\",\"folder\":\".preview2\",\"record\":"
              "\"scan.json\",\"preview\":1,\"prefix\":\"\",\"preview_file\":"
              "\"preview.dng\"}"));
  CHECK(gives(qx_scan_place_write_place,
              "{\"id\":\"a.preview3.preview4\",\"is_folder\":false}",
              "{\"id\":\"a.preview3.preview4\",\"folder\":\"a.preview3\","
              "\"record\":\"preview4.json\",\"preview\":4,\"prefix\":\"4_\","
              "\"preview_file\":\"preview4.dng\"}"));
  CHECK(gives(qx_scan_place_write_place,
              "{\"id\":\"q\\\"\\\\.preview2\",\"is_folder\":\"yes\"}",
              "{\"id\":\"q\\\"\\\\.preview2\",\"folder\":\"q\\\"\\\\\","
              "\"record\":\"preview2.json\",\"preview\":2,\"prefix\":\"2_\","
              "\"preview_file\":\"preview2.dng\"}"));
  CHECK(is_refused(qx_scan_place_write_place, "{}"));
  CHECK(is_refused(qx_scan_place_write_place, "{\"id\":7}"));
  CHECK(is_refused(qx_scan_place_write_place, "[]"));
}

static void test_previews_lowest_first_old_record_before_preview1(void) {
  CHECK(gives(qx_scan_place_write_previews,
              "{\"folder\":\"F\",\"names\":[\"preview3.json\",\"raw\","
              "\"preview1.json\",\"scan.json\",\"preview3.json\","
              "\"preview2.dng\",\"raw/preview2.json\",7,\"preview01.json\"]}",
              "{\"previews\":[{\"id\":\"F\",\"folder\":\"F\",\"record\":"
              "\"scan.json\",\"preview\":1,\"prefix\":\"\",\"preview_file\":"
              "\"preview.dng\"},{\"id\":\"F.preview1\",\"folder\":\"F\","
              "\"record\":\"preview1.json\",\"preview\":1,\"prefix\":\"1_\","
              "\"preview_file\":\"preview1.dng\"},{\"id\":\"F.preview3\","
              "\"folder\":\"F\",\"record\":\"preview3.json\",\"preview\":3,"
              "\"prefix\":\"3_\",\"preview_file\":\"preview3.dng\"}]}"));
  CHECK(gives(qx_scan_place_write_previews,
              "{\"folder\":\"F\",\"names\":[\"raw/1_01.dng\"]}",
              "{\"previews\":[]}"));
  CHECK(gives(qx_scan_place_write_previews, "{\"folder\":\"F\"}",
              "{\"previews\":[]}"));
  CHECK(is_refused(qx_scan_place_write_previews, "{\"names\":[]}"));
}

static void test_a_folder_name_of_any_length_works(void) {
  enum { FOLDER_BYTES = 100000 };
  char* folder = malloc(FOLDER_BYTES + 1);
  memset(folder, 'x', FOLDER_BYTES);
  folder[FOLDER_BYTES] = 0;
  size_t input_bytes = FOLDER_BYTES + 128;
  char* input = malloc(input_bytes);
  snprintf(input, input_bytes,
           "{\"folder\":\"%s\",\"names\":[\"preview1.json\"]}", folder);
  ft_err error;
  char* got = run(qx_scan_place_write_next, input, &error);
  CHECK(got != NULL);
  CHECK(got != NULL && strstr(got, ".preview2\"") != NULL);
  CHECK(got != NULL && strlen(got) > 2 * (size_t)FOLDER_BYTES);
  free(got);
  snprintf(input, input_bytes, "{\"id\":\"%s.preview9\"}", folder);
  got = run(qx_scan_place_write_place, input, &error);
  CHECK(got != NULL && strstr(got, "\"preview\":9") != NULL);
  free(got);
  free(input);
  free(folder);
}

#define PREVIEW_2 "\"id\":\"F.preview2\",\"record\":\"preview2.json\","
#define NO_FRAMES "\"scan\":{\"frames\":[]},"
#define UNSCANNED                                                       \
  "\"scan\":{\"frames\":[{\"n\":5,\"decision\":\"confirmed\","          \
  "\"raw\":null,\"out\":null,\"failed\":{\"why\":\"x\"},\"earlier\":[]" \
  "}]},"
#define NOT_EMPTY "{\"empty\":false}"

static bool empty_gives(const char* place_and_scan, int first_frame,
                        const char* names, const char* tasks,
                        const char* want) {
  char input[1600];
  snprintf(input, sizeof input,
           "{%s\"first_frame\":%d,\"names\":[%s],\"tasks\":[%s]}",
           place_and_scan, first_frame, names, tasks);
  return gives(qx_scan_place_write_empty, input, want);
}

static void test_an_empty_preview_names_its_own_files(void) {
  CHECK(empty_gives(
    PREVIEW_2 UNSCANNED, 5,
    "\"preview1.json\",\"raw/1_01.dng\",\"preview2.json\","
    "\"raw/preview2.dng\",\"raw/preview2_002.dng\",\"raw/preview1_002.dng\","
    "\"focus/05-06_001_-50.dng\",\"focus/02_001_0.dng\",\"scan.log\"",
    "{\"id\":3,\"strip\":\"F.preview2\",\"kind\":\"scan\","
    "\"state\":\"failed\"},"
    "{\"id\":4,\"strip\":\"F.preview1\",\"kind\":\"scan\","
    "\"state\":\"running\"},"
    "{\"id\":2,\"strip\":\"F.preview2\",\"kind\":\"preview\","
    "\"state\":\"done\"}",
    "{\"empty\":true,\"own\":[\"raw/preview2.dng\",\"raw/preview2_002.dng\","
    "\"focus/05-06_001_-50.dng\"],\"rest\":[\"preview1.json\","
    "\"raw/1_01.dng\",\"raw/preview1_002.dng\",\"focus/02_001_0.dng\","
    "\"scan.log\"],\"tasks\":[3,2],\"alone\":false}"));
}

static void test_only_logs_beside_an_empty_preview_leave_it_alone(void) {
  CHECK(empty_gives(PREVIEW_2 NO_FRAMES, 1,
                    "\"preview2.json\",\"scan.log\",\"scan_12.log\"", "",
                    "{\"empty\":true,\"own\":[],\"rest\":[\"scan.log\","
                    "\"scan_12.log\"],\"tasks\":[],\"alone\":true}"));
  CHECK(empty_gives(PREVIEW_2 NO_FRAMES, 1, "\"preview2.json\",\"scan_.log\"",
                    "",
                    "{\"empty\":true,\"own\":[],\"rest\":[\"scan_.log\"],"
                    "\"tasks\":[],\"alone\":false}"));
}

static void test_an_old_empty_scan_owns_the_old_image_names(void) {
  CHECK(empty_gives(
    "\"id\":\"F\",\"record\":\"scan.json\"," NO_FRAMES, 1,
    "\"scan.json\",\"raw/strip.dng\",\"raw/preview.dng\","
    "\"raw/preview_002.dng\",\"notes.txt\"",
    "",
    "{\"empty\":true,\"own\":[\"raw/strip.dng\",\"raw/preview.dng\","
    "\"raw/preview_002.dng\"],\"rest\":[\"notes.txt\"],\"tasks\":[],"
    "\"alone\":false}"));
}

static void test_a_preview_with_a_scan_is_not_empty(void) {
  static const char* const FRAMES[] = {
    "{\"n\":5,\"raw\":{\"file\":\"raw/2_05.dng\"}}",
    "{\"n\":5,\"raw\":null,\"out\":{\"file\":\"out/2_05.jpg\"}}",
    "{\"n\":5,\"raw\":null,\"earlier\":[\"out/2_05.jpg\"]}",
  };
  static const char* const FILES[] = {
    "\"raw/2_05.dng\"",  "\"out/2_05-dog.jpg\"", "\"out/thumbs/2_05.jpg\"",
    "\"preview3.json\"", "\"raw/3_07.dng\"",
  };
  static const char* const TASKS[] = {
    "\"kind\":\"preview\",\"state\":\"running\"",
    "\"kind\":\"scan\",\"state\":\"queued\"",
    "\"kind\":\"scan\",\"state\":\"waiting\"",
    "\"kind\":\"scan\",\"state\":\"done\"",
    "\"kind\":\"scan\"",
  };
  for(size_t index = 0; index < sizeof FRAMES / sizeof *FRAMES; index++) {
    char facts[400];
    snprintf(facts, sizeof facts, PREVIEW_2 "\"scan\":{\"frames\":[%s]},",
             FRAMES[index]);
    CHECK(empty_gives(facts, 5, "\"preview2.json\"", "", NOT_EMPTY));
  }
  for(size_t index = 0; index < sizeof FILES / sizeof *FILES; index++)
    CHECK(empty_gives(PREVIEW_2 UNSCANNED, 5, FILES[index], "", NOT_EMPTY));
  for(size_t index = 0; index < sizeof TASKS / sizeof *TASKS; index++) {
    char task[200];
    snprintf(task, sizeof task, "{\"id\":3,\"strip\":\"F.preview2\",%s}",
             TASKS[index]);
    CHECK(empty_gives(PREVIEW_2 UNSCANNED, 5, "", task, NOT_EMPTY));
  }
}

static void test_empty_refuses_facts_it_cannot_judge(void) {
  CHECK(is_refused(qx_scan_place_write_empty, "{}"));
  CHECK(is_refused(qx_scan_place_write_empty,
                   "{" PREVIEW_2 "\"names\":[],\"tasks\":[]}"));
  CHECK(is_refused(qx_scan_place_write_empty,
                   "{" PREVIEW_2 NO_FRAMES "\"first_frame\":1,"
                   "\"tasks\":[]}"));
  CHECK(is_refused(qx_scan_place_write_empty,
                   "{" PREVIEW_2 NO_FRAMES "\"first_frame\":1,"
                   "\"names\":[]}"));
  CHECK(is_refused(qx_scan_place_write_empty,
                   "{" PREVIEW_2 NO_FRAMES "\"names\":[],\"tasks\":[]}"));
}

static void test_random_facts_never_crash_and_answer_json(void) {
  static const char* const PIECES[] = {
    "{",
    "}",
    "[",
    "]",
    ",",
    ":",
    "\"",
    "\\",
    "null",
    "1",
    "-1",
    "2.5",
    "1e999",
    "\"names\"",
    "\"frames\"",
    "\"preview\"",
    "\"folder\"",
    "\"id\"",
    "\"is_folder\"",
    "true",
    "\"raw/1_01.dng\"",
    "\"preview2.json\"",
    "\"scan.json\"",
    "\"out/thumbs/00-1.jpg\"",
    "\"F.preview9\"",
    "\"99999999999999999999\"",
    "\"\"",
    "\"/\"",
    "\"raw/\"",
    "\"scan\"",
    "\"tasks\"",
    "\"first_frame\"",
    "\"record\"",
    "\"focus/05_\"",
  };
  static place_call* const CALLS[] = {
    qx_scan_place_write_place, qx_scan_place_write_previews,
    qx_scan_place_write_next,  qx_scan_place_write_first_frame,
    qx_scan_place_write_empty,
  };
  uint32_t state = 12345;
  for(int round = 0; round < 20000; round++) {
    char input[400] = "";
    int count = 1 + (int)(state % 24);
    for(int piece = 0; piece < count; piece++) {
      state = state * 1664525u + 1013904223u;
      strcat(input, PIECES[(state >> 8) % (sizeof PIECES / sizeof *PIECES)]);
    }
    state = state * 1664525u + 1013904223u;
    ft_err error;
    char* got = run(CALLS[(state >> 8) % 5], input, &error);
    if(got != NULL) {
      qx_json* parsed = qx_json_parse(got, strlen(got), &error);
      CHECK(parsed != NULL);
      qx_json_free(parsed);
    }
    free(got);
  }
}

static void test_the_next_number_follows_the_highest_in_the_folder(void) {
  place_call* next = qx_scan_place_write_next_number;
  CHECK(gives(next, "{\"held\":[],\"names\":[]}", "{\"number\":1}"));
  CHECK(gives(next, "{\"held\":[2,null,1],\"names\":[\"raw/1_01.dng\"]}",
              "{\"number\":3}"));
  CHECK(gives(next, "{\"held\":[1],\"names\":[\"out/thumbs/2_07_2.jpg\"]}",
              "{\"number\":8}"));
  CHECK(gives(next,
              "{\"held\":[1],\"names\":[\"raw/05.dng\",\"focus/40.png\","
              "\"preview9.json\",\"raw/preview50.dng\"]}",
              "{\"number\":6}"));
}

static void test_the_last_numbers_of_a_folder_fill_the_gaps(void) {
  place_call* next = qx_scan_place_write_next_number;
  CHECK(gives(next, "{\"held\":[1,2,99],\"names\":[\"raw/1_03.dng\"]}",
              "{\"number\":4}"));
  char every_number[512] = "{\"names\":[],\"held\":[1";
  ft_text_buffer text = {every_number, sizeof every_number,
                         strlen(every_number)};
  for(int number = 2; number <= QX_SCAN_PLACE_MOST_FRAMES; number++)
    ft_append_format(&text, ",%d", number);
  ft_append_text(&text, "]}");
  CHECK(is_refused(next, every_number));
  CHECK(is_refused(next, "{\"held\":[]}"));
  CHECK(is_refused(next, "{\"names\":[]}"));
}

static void test_only_the_highest_number_without_a_file_is_free(void) {
  place_call* free_number = qx_scan_place_write_is_number_free;
  CHECK(gives(free_number,
              "{\"number\":3,\"held_by_others\":[1,2],"
              "\"names\":[\"raw/1_02.dng\"]}",
              "{\"free\":true}"));
  CHECK(gives(free_number,
              "{\"number\":2,\"held_by_others\":[1,3],\"names\":[]}",
              "{\"free\":false}"));
  CHECK(gives(free_number,
              "{\"number\":3,\"held_by_others\":[],"
              "\"names\":[\"raw/1_03.dng\"]}",
              "{\"free\":false}"));
  CHECK(gives(free_number,
              "{\"number\":3,\"held_by_others\":[],"
              "\"names\":[\"out/2_04.jpg\"]}",
              "{\"free\":false}"));
  CHECK(is_refused(free_number, "{\"held_by_others\":[],\"names\":[]}"));
}

int main(void) {
  test_the_next_number_follows_the_highest_in_the_folder();
  test_the_last_numbers_of_a_folder_fill_the_gaps();
  test_only_the_highest_number_without_a_file_is_free();
  test_an_empty_preview_names_its_own_files();
  test_only_logs_beside_an_empty_preview_leave_it_alone();
  test_an_old_empty_scan_owns_the_old_image_names();
  test_a_preview_with_a_scan_is_not_empty();
  test_empty_refuses_facts_it_cannot_judge();
  test_next_and_first_frame_per_folder();
  test_next_always_answers_the_new_layout();
  test_files_of_a_lost_old_record_are_not_reused();
  test_first_frame_counts_the_given_frames();
  test_file_names_read_as_old_or_new();
  test_huge_numbers_are_ignored();
  test_place_ids();
  test_previews_lowest_first_old_record_before_preview1();
  test_a_folder_name_of_any_length_works();
  test_random_facts_never_crash_and_answer_json();
  return TEST_DONE();
}
