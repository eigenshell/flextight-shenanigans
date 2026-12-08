/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_job_text.h"
#include "test/ftest.h"

static const char THREE_DETECTED_FRAMES[] =
  "[strip]\nfilm = negative\nholder = 24x217\n"
  "\n[frame 1]\ntype = full\ninclude = yes\nppi = 0\n"
  "window = 1.000 2.000 36.000 24.000   # y0 x0 length width, mm\n"
  "\n[frame 2]\ntype = full\ninclude = yes\nppi = 0\n"
  "window = 1.000 40.000 36.000 24.000   # y0 x0 length width, mm\n"
  "focus_probe = yes   # a focus probe before its window\n"
  "\n[frame 3]\ntype = full\ninclude = yes\nppi = 0\n"
  "window = 1.000 78.000 36.000 24.000   # y0 x0 length width, mm\n";

static bool structural(const char* text) {
  return qx_job_text_is_structural(text, strlen(text));
}

static void test_detected_frames_are_not_structural(void) {
  CHECK(structural(THREE_DETECTED_FRAMES) == false);
  CHECK(structural("") == false);
}

static void test_a_user_frame_anywhere_is_structural(void) {
  CHECK(structural("[frame 1]\ntype = user\n"));
  CHECK(structural("[frame 1]\ntype = user # drawn\n"));
  CHECK(structural("[frame 1]\ntype = users\n") == false);
  CHECK(structural("[frame 1]\ntype = user_x\n") == false);
}

static void test_a_retired_number_is_next_frame_above_highest_plus_one(void) {
  CHECK(structural("[frame 2]\nnext_frame = 4\n"));
  CHECK(structural("[frame 2]\nnext_frame = 3\n") == false);
  CHECK(structural("[frame 2]\nnext_frame = 9\nnext_frame = 3\n") == false);
}

static void test_is_structural_reads_frame_n_at_line_start_whatever_follows(
  void) {
  CHECK(structural("[frame 7] x\nnext_frame = 8\n") == false);
  CHECK(structural(" [frame 7]\nnext_frame = 8\n"));
}

static int changed_is(const char* was, const char* now, const char* want) {
  char* got = qx_job_text_changed(was, strlen(was), now, strlen(now));
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "changed %s, want %s\n", got, want);
  free(got);
  return same;
}

static char* job_with(const char* old, const char* replacement) {
  const char* at = strstr(THREE_DETECTED_FRAMES, old);
  CHECK(at != NULL);
  size_t before = (size_t)(at - THREE_DETECTED_FRAMES);
  char* text = malloc(sizeof THREE_DETECTED_FRAMES + strlen(replacement));
  memcpy(text, THREE_DETECTED_FRAMES, before);
  strcpy(text + before, replacement);
  strcat(text, at + strlen(old));
  return text;
}

static void test_a_job_against_itself_has_no_change(void) {
  CHECK(changed_is(THREE_DETECTED_FRAMES, THREE_DETECTED_FRAMES, "[]"));
}

static void test_a_crop_changes_the_window_but_its_comment_and_spaces_do_not(
  void) {
  char* crop = job_with("1.000 40.000", "2.000 40.000");
  CHECK(changed_is(THREE_DETECTED_FRAMES, crop, "[2]"));
  char* spaced = job_with("1.000 40.000 36.000 24.000   #",
                          "1.000 40.000 36.000 24.000  #x ");
  CHECK(changed_is(THREE_DETECTED_FRAMES, spaced, "[]"));
  free(crop);
  free(spaced);
}

static void test_ppi_and_probe_are_not_compared(void) {
  char* quiet = job_with("[frame 3]\ntype = full\ninclude = yes\nppi = 0",
                         "[frame 3]\ntype = full\nppi = 300");
  CHECK(changed_is(THREE_DETECTED_FRAMES, quiet, "[]"));
  free(quiet);
}

static void
test_include_is_not_compared_so_a_frame_skipped_since_an_edit_is_not_undone(
  void) {
  char* skipped = job_with("[frame 3]\ntype = full\ninclude = yes",
                           "[frame 3]\ntype = full\ninclude = no");
  CHECK(changed_is(THREE_DETECTED_FRAMES, skipped, "[]"));
  free(skipped);
}

static void test_gone_and_new_frames_list_the_old_texts_first(void) {
  CHECK(changed_is(THREE_DETECTED_FRAMES,
                   "[frame 4]\n[frame 2]\n[frame 1]\ntype = full\n",
                   "[1,2,3,4]"));
  CHECK(
    changed_is("[frame 9]\n[frame 1]\n", "[frame 5]\n[frame 1]\n", "[9,5]"));
}

static void test_numbers_past_the_largest_array_index_follow_in_text_order(
  void) {
  CHECK(changed_is("[frame 5000000000]\n[frame 3]\n[frame 4294967295]\n", "",
                   "[3,5000000000,4294967295]"));
}

static void test_a_number_written_twice_over_is_one_frame_with_its_last_lines(
  void) {
  CHECK(changed_is("[frame 42]\ntype = a\n[frame 0042]\ntype = b\n",
                   "[frame 42]\ntype = b\n", "[]"));
}

static void test_lines_after_another_section_are_still_the_last_frames(void) {
  CHECK(changed_is("[frame 1]\n[strip]\ntype = x\n", "[frame 1]\n", "[1]"));
}

static void test_frame_0_is_a_frame_without_lines(void) {
  CHECK(changed_is("[frame 0]\ntype = x\n", "[frame 0]\n", "[]"));
  CHECK(changed_is("[frame 0]\n", "", "[0]"));
}

static void test_a_frame_line_with_more_on_it_is_not_a_section(void) {
  CHECK(changed_is("[frame 1] x\n", "", "[]"));
}

static int probes_are(const char* text, const int32_t* frame_and_probe_pairs,
                      size_t pair_count, int32_t default_probe,
                      const char* want) {
  char* got = qx_job_text_with_probes(text, strlen(text), frame_and_probe_pairs,
                                      pair_count, default_probe);
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "probes:\n%s\nwant:\n%s\n", got, want);
  free(got);
  return same;
}

static const char PROBE_TEXT[] =
  "[strip]\nfilm = negative\n\n[frame 1]\ntype = full\n"
  "focus_probe = yes   # a focus probe\n\n[frame 2]\ntype = full\n";

static void test_the_pages_probes_replace_the_texts(void) {
  static const int32_t FRAME_2_PROBES_FRAME_1_NOT[] = {1, 0, 2, 1};
  CHECK(probes_are(PROBE_TEXT, FRAME_2_PROBES_FRAME_1_NOT, 2, 0,
                   "[strip]\nfilm = negative\n\n[frame 1]\ntype = full\n"
                   "\n[frame 2]\nfocus_probe = yes\ntype = full\n"));
}

static void test_with_no_pairs_held_every_frame_takes_the_default(void) {
  CHECK(
    probes_are(PROBE_TEXT, NULL, 0, 1,
               "[strip]\nfilm = negative\n\n[frame 1]\nfocus_probe = yes\n"
               "type = full\n\n[frame 2]\nfocus_probe = yes\ntype = full\n"));
  CHECK(probes_are(PROBE_TEXT, NULL, 0, 0,
                   "[strip]\nfilm = negative\n\n[frame 1]\ntype = full\n"
                   "\n[frame 2]\ntype = full\n"));
}

static void test_no_final_newline_stays_so_and_an_empty_text_stays_empty(void) {
  CHECK(probes_are("[frame 3]", NULL, 0, 1, "[frame 3]\nfocus_probe = yes"));
  CHECK(probes_are("", NULL, 0, 1, ""));
  CHECK(probes_are("focus_probe = yes\n", NULL, 0, 1, ""));
}

int main(void) {
  test_detected_frames_are_not_structural();
  test_a_user_frame_anywhere_is_structural();
  test_a_retired_number_is_next_frame_above_highest_plus_one();
  test_is_structural_reads_frame_n_at_line_start_whatever_follows();
  test_a_job_against_itself_has_no_change();
  test_a_crop_changes_the_window_but_its_comment_and_spaces_do_not();
  test_ppi_and_probe_are_not_compared();
  test_include_is_not_compared_so_a_frame_skipped_since_an_edit_is_not_undone();
  test_gone_and_new_frames_list_the_old_texts_first();
  test_numbers_past_the_largest_array_index_follow_in_text_order();
  test_a_number_written_twice_over_is_one_frame_with_its_last_lines();
  test_lines_after_another_section_are_still_the_last_frames();
  test_frame_0_is_a_frame_without_lines();
  test_a_frame_line_with_more_on_it_is_not_a_section();
  test_the_pages_probes_replace_the_texts();
  test_with_no_pairs_held_every_frame_takes_the_default();
  test_no_final_newline_stays_so_and_an_empty_text_stays_empty();
  return TEST_DONE();
}
