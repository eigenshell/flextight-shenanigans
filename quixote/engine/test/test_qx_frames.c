/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "ft_preview.h"
#include "qx_frames.h"
#include "qx_job_text.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define FRAME_ALONG_MM 36.0
#define FRAME_ACROSS_MM 20.0
#define FIRST_FRAME_AT_MM 10.0
#define GAP_MM 4.0
#define ACROSS_AT_MM 1.0
#define DETECTOR_INDEX 5
#define SLIVER_ACROSS_MM 3.5

static qx_frames* new_strip(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE, 1);
  return frames;
}

static void box_at_mm(double along_mm, double along_length_mm, double box[4]) {
  ft_axes axes;
  qx_frames_preview_axes_else_on("", 0, FT_DEFAULT_CCD_CENTRE_PIXEL, NULL,
                                 &axes);
  box[0] = (along_mm - axes.line_0_centre_along_mm) / axes.mm_per_line;
  box[1] = (ACROSS_AT_MM - axes.pixel_0_centre_across_mm) / axes.mm_per_pixel;
  box[2] = along_length_mm / axes.mm_per_line;
  box[3] = FRAME_ACROSS_MM / axes.mm_per_pixel;
}

static int32_t add_frame_at_mm(qx_frames* frames, double along_mm,
                               qx_frames_edit* edit, ft_err* error) {
  double box[4];
  box_at_mm(along_mm, FRAME_ALONG_MM, box);
  return qx_frames_add(frames, &ft_lens_default, box, "", 0, edit, error);
}

static void test_every_edit_wants_a_job_first(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  CHECK(qx_frames_merge(frames, &ft_lens_default, 1, &edit, &error) == -1);
  CHECK(strcmp(error.message, "no strip.job") == 0);
  CHECK(qx_frames_plan_else_base_or_null(frames) == NULL);
  free(frames);
}

static void test_an_added_frame_asks_for_its_preview(void) {
  qx_frames* frames = new_strip();
  qx_frames_edit edit;
  ft_err error = {""};
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM, &edit, &error) == 0);
  CHECK(edit.number_count == 1 && edit.numbers[0] == 1);
  CHECK(edit.recut_count == 1 && edit.recut[0] == 1);
  CHECK(edit.dropped_count == 0);
  CHECK(frames->base.frame_count == 1);
  CHECK(frames->base.next_frame_number == 2);
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM + 1, &edit, &error) == -1);
  CHECK(strcmp(error.message, "the new frame: it overlaps frame 1") == 0);
  CHECK(frames->base.frame_count == 1);
  free(frames);
}

static void test_a_refusal_says_the_frames_by_their_labels(void) {
  static const char LABELS[] = "{\"1\":\"C\"}";
  qx_frames* frames = new_strip();
  qx_frames_edit edit;
  ft_err error = {""};
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM, &edit, &error) == 0);
  CHECK(qx_frames_take_labels(frames, LABELS, sizeof LABELS - 1, &error) == 0);
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM + 1, &edit, &error) == -1);
  CHECK(strcmp(error.message, "the new frame: it overlaps frame C") == 0);
  CHECK(qx_frames_merge(frames, &ft_lens_default, 1, &edit, &error) == -1);
  CHECK(strcmp(error.message,
               "frame C is the last frame in strip order: nothing to merge it "
               "with") == 0);
  free(frames);
}

static void test_a_merge_keeps_the_lower_number_and_drops_the_other(void) {
  qx_frames* frames = new_strip();
  qx_frames_edit edit;
  ft_err error = {""};
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM, &edit, &error) == 0);
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM + FRAME_ALONG_MM + GAP_MM,
                        &edit, &error) == 0);
  CHECK(qx_frames_merge(frames, &ft_lens_default, 2, &edit, &error) == -1);
  CHECK(strstr(error.message, "nothing to merge it with") != NULL);
  CHECK(qx_frames_merge(frames, &ft_lens_default, 1, &edit, &error) == 0);
  CHECK(edit.number_count == 1 && edit.numbers[0] == 1);
  CHECK(edit.dropped_count == 1 && edit.dropped[0] == 2);
  CHECK(edit.recut_count == 1 && edit.recut[0] == 1);
  CHECK(frames->base.frame_count == 1);
  free(frames);
}

static void test_the_edit_reply_carries_the_numbers_and_the_job(void) {
  qx_frames* frames = new_strip();
  qx_frames_edit edit;
  qx_out reply = {NULL, 0, 0};
  ft_err error = {""};
  CHECK(add_frame_at_mm(frames, FIRST_FRAME_AT_MM, &edit, &error) == 0);
  CHECK(qx_frames_edit_json(frames, &edit, &reply, &error) == 0);
  CHECK(reply.length > 12 &&
        memcmp(reply.bytes, "{\"n\":[1],\"text\":", 16) == 0);
  qx_out_free(&reply);
  free(frames);
}

static void test_a_detected_frame_brings_the_film_base(void) {
  qx_frames* frames = new_strip();
  ft_stream_frame detected;
  ft_job_frame added;
  const float base[3] = {0.5f, 0.4f, 0.3f};
  uint32_t generation = frames->film_base_generation;
  ft_err error = {""};
  memset(&detected, 0, sizeof detected);
  detected.index = DETECTOR_INDEX;
  detected.along_start_mm = FIRST_FRAME_AT_MM;
  detected.along_end_mm = FIRST_FRAME_AT_MM + FRAME_ALONG_MM;
  detected.across_start_mm = ACROSS_AT_MM;
  detected.across_end_mm = ACROSS_AT_MM + FRAME_ACROSS_MM;
  CHECK(qx_frames_add_detected(frames, &detected, base, true, &added, &error) ==
        0);
  CHECK(added.number == DETECTOR_INDEX);
  CHECK(frames->base.next_frame_number == DETECTOR_INDEX + 1);
  CHECK(frames->base.has_film_base);
  CHECK(frames->film_base_generation == generation + 1);
  CHECK(qx_frames_add_detected(frames, &detected, base, true, &added, &error) ==
        0);
  CHECK(added.number == DETECTOR_INDEX + 1);
  CHECK(frames->film_base_generation == generation + 1);
  free(frames);
}

static void add_detected_at_mm(qx_frames* frames, uint32_t index,
                               double along_mm) {
  const float base[3] = {0.5f, 0.4f, 0.3f};
  ft_stream_frame detected;
  ft_job_frame added;
  ft_err error = {""};
  memset(&detected, 0, sizeof detected);
  detected.index = index;
  detected.along_start_mm = along_mm;
  detected.along_end_mm = along_mm + FRAME_ALONG_MM;
  detected.across_start_mm = ACROSS_AT_MM;
  detected.across_end_mm = ACROSS_AT_MM + FRAME_ACROSS_MM;
  CHECK(qx_frames_add_detected(frames, &detected, base, true, &added, &error) ==
        0);
}

static qx_frames* strip_with_detected_frames(int32_t count, double shift_mm) {
  qx_frames* frames = new_strip();
  for(int32_t i = 0; i < count; i++)
    add_detected_at_mm(
      frames, (uint32_t)(i + 1),
      FIRST_FRAME_AT_MM + i * (FRAME_ALONG_MM + GAP_MM) + shift_mm);
  return frames;
}

static void move_frame_to_mm(qx_frames* frames, int32_t number, double along_mm,
                             double along_length_mm) {
  qx_frames_edit edit;
  ft_err error = {""};
  double box[4];
  box_at_mm(along_mm, along_length_mm, box);
  CHECK(qx_frames_move_box(frames, &ft_lens_default, number, box, "", 0, &edit,
                           &error) == 0);
}

static int32_t preview_again(const qx_frames* before, qx_frames* after,
                             qx_frames_edit* edit) {
  qx_out old = {NULL, 0, 0};
  ft_err error = {""};
  CHECK(qx_frames_job_text(&before->base, &old, &error) == 0);
  CHECK(qx_job_text_is_structural((const char*)old.bytes, old.length));
  int32_t status = qx_frames_redetect(
    after, &ft_lens_default, (const char*)old.bytes, old.length, edit, &error);
  if(status != 0) printf("redetect: %s\n", error.message);
  qx_out_free(&old);
  return status;
}

static void check_frame_along_mm(const qx_frames* frames, int32_t number,
                                 double along_mm, double along_length_mm) {
  int32_t slot = qx_frames_find_slot_or_minus1(&frames->base, number);
  CHECK(slot >= 0);
  CHECK_NEAR(frames->base.frames[slot].along_start_mm, along_mm, 2e-3);
  CHECK_NEAR(frames->base.frames[slot].along_length_mm, along_length_mm, 2e-3);
}

static void test_a_moved_border_survives_preview_again(void) {
  qx_frames* before = strip_with_detected_frames(3, 0);
  qx_frames* after = strip_with_detected_frames(3, 2);
  qx_frames_edit edit;
  move_frame_to_mm(before, 2, 53, 30);
  CHECK(preview_again(before, after, &edit) == 0);
  CHECK(after->base.frame_count == 3);
  CHECK(edit.number_count == 1 && edit.numbers[0] == 2);
  check_frame_along_mm(after, 1, 12, FRAME_ALONG_MM);
  check_frame_along_mm(after, 2, 55, 30);
  check_frame_along_mm(after, 3, 92, FRAME_ALONG_MM);
  free(before);
  free(after);
}

static void test_preview_again_keeps_a_neighbour_the_moved_border_reaches(
  void) {
  qx_frames* before = strip_with_detected_frames(3, 0);
  qx_frames* after = strip_with_detected_frames(3, 2);
  qx_frames_edit edit;
  move_frame_to_mm(before, 2, 49, 42);
  CHECK(preview_again(before, after, &edit) == 0);
  CHECK(after->base.frame_count == 3);
  check_frame_along_mm(after, 1, 12, FRAME_ALONG_MM);
  check_frame_along_mm(after, 2, 51, 42);
  check_frame_along_mm(after, 3, 92, FRAME_ALONG_MM);
  free(before);
  free(after);
}

static void test_preview_again_keeps_two_moved_borders_that_overlap(void) {
  qx_frames* before = strip_with_detected_frames(3, 0);
  qx_frames* after = strip_with_detected_frames(3, 2);
  qx_frames_edit edit;
  move_frame_to_mm(before, 1, 10, 41);
  move_frame_to_mm(before, 2, 49, 37);
  CHECK(preview_again(before, after, &edit) == 0);
  CHECK(after->base.frame_count == 3);
  check_frame_along_mm(after, 1, 12, 41);
  check_frame_along_mm(after, 2, 51, 37);
  check_frame_along_mm(after, 3, 92, FRAME_ALONG_MM);
  free(before);
  free(after);
}

static void test_a_border_under_3_mm_survives_preview_again(void) {
  qx_frames* before = strip_with_detected_frames(3, 0);
  qx_frames* after = strip_with_detected_frames(3, 2);
  qx_frames_edit edit;
  move_frame_to_mm(before, 2, 53, 2);
  CHECK(preview_again(before, after, &edit) == 0);
  CHECK(after->base.frame_count == 3);
  check_frame_along_mm(after, 2, 55, 2);
  free(before);
  free(after);
}

static void test_preview_axes_follow_the_header_ppi(void) {
  static const char AT_266[] = "px=666\nppi=266.6667\nx=2\nbin=12\n";
  static const char AT_525[] = "px=666\nppi=525\nx=2\nbin=12\n";
  ft_axes standard, at_525, at_266;
  qx_frames_preview_axes_else_on("", 0, FT_DEFAULT_CCD_CENTRE_PIXEL, NULL,
                                 &standard);
  qx_frames_preview_axes_else_on(AT_525, strlen(AT_525),
                                 FT_DEFAULT_CCD_CENTRE_PIXEL, NULL, &at_525);
  qx_frames_preview_axes_else_on(AT_266, strlen(AT_266),
                                 FT_DEFAULT_CCD_CENTRE_PIXEL, NULL, &at_266);
  CHECK_NEAR(standard.mm_per_line, 25.4 / 525, 1e-12);
  CHECK_NEAR(at_525.mm_per_line, standard.mm_per_line, 1e-12);
  CHECK_NEAR(at_525.mm_per_pixel, standard.mm_per_pixel, 1e-12);
  CHECK_NEAR(at_266.mm_per_line, 25.4 / 266.6667, 1e-12);
  CHECK_NEAR(at_266.mm_per_pixel, standard.mm_per_pixel * 525 / 266.6667, 1e-9);
}

static const char PREVIEW_ON_3X6X6[] =
  "px=666\nppi=266.6667\nx=2\nbin=12\nholder=3x6x6\n";

static void box_on_3x6x6(double along_mm, double across_mm,
                         double across_width_mm, double box[4]) {
  ft_axes axes;
  qx_frames_preview_axes_else_on(PREVIEW_ON_3X6X6, strlen(PREVIEW_ON_3X6X6),
                                 FT_DEFAULT_CCD_CENTRE_PIXEL, NULL, &axes);
  box[0] = (along_mm - axes.line_0_centre_along_mm) / axes.mm_per_line;
  box[1] = (across_mm - axes.pixel_0_centre_across_mm) / axes.mm_per_pixel;
  box[2] = FRAME_ALONG_MM / axes.mm_per_line;
  box[3] = across_width_mm / axes.mm_per_pixel;
}

static void test_frame_dragged_past_3x6x6_width_moves_back_inside(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  double box[4];
  qx_frames_begin_strip(frames, "3x6x6", FT_FILM_NEGATIVE, 1);
  box_on_3x6x6(FIRST_FRAME_AT_MM, ACROSS_AT_MM, FRAME_ACROSS_MM, box);
  CHECK(qx_frames_add(frames, &ft_lens_default, box, PREVIEW_ON_3X6X6,
                      strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 50, FRAME_ACROSS_MM, box);
  CHECK(qx_frames_move_box(frames, &ft_lens_default, 1, box, PREVIEW_ON_3X6X6,
                           strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 37.6, 1e-6);
  CHECK_NEAR(frames->base.frames[0].across_start_mm +
               frames->base.frames[0].across_width_mm,
             57.6, 1e-6);
  free(frames);
}

static void test_box_over_the_whole_3x6x6_preview_is_clipped_to_the_holder(
  void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  double box[4];
  qx_frames_begin_strip(frames, "3x6x6", FT_FILM_NEGATIVE, 1);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 0, 0, box);
  box[1] = 0;
  box[3] = FT_PREVIEW_PIXEL_COUNT;
  CHECK(qx_frames_add(frames, &ft_lens_default, box, PREVIEW_ON_3X6X6,
                      strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  CHECK(frames->base.frame_count == 1);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 0, 1e-6);
  CHECK_NEAR(frames->base.frames[0].across_width_mm, 57.6, 1e-6);
  free(frames);
}

static void test_preview_meta_without_a_holder_reads_as_offset_0(void) {
  static const char WITHOUT_HOLDER[] = "px=666\nppi=525\nx=2\nbin=12\n";
  static const char ON_24X217[] =
    "px=666\nppi=525\nx=2\nbin=12\nholder=24x217\n";
  ft_axes without_holder, on_24x217;
  qx_frames_preview_axes_else_on(WITHOUT_HOLDER, strlen(WITHOUT_HOLDER),
                                 FT_DEFAULT_CCD_CENTRE_PIXEL, NULL,
                                 &without_holder);
  qx_frames_preview_axes_else_on(ON_24X217, strlen(ON_24X217),
                                 FT_DEFAULT_CCD_CENTRE_PIXEL, NULL, &on_24x217);
  CHECK(memcmp(&without_holder, &on_24x217, sizeof on_24x217) == 0);
}

static void test_box_dragged_wholly_past_3x6x6_width_moves_back_across(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  double box[4];
  qx_frames_begin_strip(frames, "3x6x6", FT_FILM_NEGATIVE, 1);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 58, SLIVER_ACROSS_MM, box);
  CHECK(qx_frames_add(frames, &ft_lens_default, box, PREVIEW_ON_3X6X6,
                      strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 54.1, 1e-6);
  CHECK_NEAR(frames->base.frames[0].across_width_mm, SLIVER_ACROSS_MM, 1e-6);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 20, FRAME_ACROSS_MM, box);
  CHECK(qx_frames_move_box(frames, &ft_lens_default, 1, box, PREVIEW_ON_3X6X6,
                           strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 58, SLIVER_ACROSS_MM, box);
  CHECK(qx_frames_move_box(frames, &ft_lens_default, 1, box, PREVIEW_ON_3X6X6,
                           strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 54.1, 1e-6);
  CHECK_NEAR(frames->base.frames[0].across_start_mm +
               frames->base.frames[0].across_width_mm,
             57.6, 1e-6);
  box_on_3x6x6(FIRST_FRAME_AT_MM, -10, SLIVER_ACROSS_MM, box);
  CHECK(qx_frames_move_box(frames, &ft_lens_default, 1, box, PREVIEW_ON_3X6X6,
                           strlen(PREVIEW_ON_3X6X6), &edit, &error) == 0);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 0, 1e-6);
  CHECK_NEAR(frames->base.frames[0].across_width_mm, SLIVER_ACROSS_MM, 1e-6);
  free(frames);
}

static void test_3x6x6_edit_on_a_meta_without_holder_uses_the_strips(void) {
  static const char PREVIEW_WITHOUT_HOLDER[] =
    "px=666\nppi=266.6667\nx=2\nbin=12\n";
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  double box[4];
  qx_frames_begin_strip(frames, "3x6x6", FT_FILM_NEGATIVE, 1);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 20, FRAME_ACROSS_MM, box);
  CHECK(qx_frames_add(frames, &ft_lens_default, box, PREVIEW_WITHOUT_HOLDER,
                      strlen(PREVIEW_WITHOUT_HOLDER), &edit, &error) == 0);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 20, 0.05);
  box_on_3x6x6(FIRST_FRAME_AT_MM, 30, FRAME_ACROSS_MM, box);
  CHECK(qx_frames_move_box(frames, &ft_lens_default, 1, box,
                           PREVIEW_WITHOUT_HOLDER,
                           strlen(PREVIEW_WITHOUT_HOLDER), &edit, &error) == 0);
  CHECK_NEAR(frames->base.frames[0].across_start_mm, 30, 0.05);
  free(frames);
}

static ft_stream_frame detected_at(int32_t index) {
  ft_stream_frame detected;
  memset(&detected, 0, sizeof detected);
  detected.index = (uint32_t)index;
  detected.along_start_mm = 10.0 + 40.0 * (index - 1);
  detected.along_end_mm = detected.along_start_mm + FRAME_ALONG_MM;
  detected.across_start_mm = ACROSS_AT_MM;
  detected.across_end_mm = ACROSS_AT_MM + FRAME_ACROSS_MM;
  return detected;
}

static void add_detected_frames(qx_frames* frames, int32_t first_index,
                                int32_t count) {
  const float base[3] = {0.5f, 0.5f, 0.5f};
  for(int32_t index = first_index; index < first_index + count; index++) {
    ft_stream_frame detected = detected_at(index);
    ft_job_frame added;
    ft_err error = {""};
    CHECK(qx_frames_add_detected(frames, &detected, base, true, &added,
                                 &error) == 0);
  }
}

static void test_detected_frames_count_up_from_the_first_frame_number(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE, 13);
  CHECK(frames->base.next_frame_number == 13);
  add_detected_frames(frames, 1, 3);
  CHECK(frames->base.frame_count == 3);
  CHECK(frames->base.frames[0].number == 13);
  CHECK(frames->base.frames[1].number == 14);
  CHECK(frames->base.frames[2].number == 15);
  CHECK(frames->base.next_frame_number == 16);
  double cut[4];
  box_at_mm(10.0 + 40.0 + FRAME_ALONG_MM / 2, 0, cut);
  CHECK(qx_frames_split(frames, &ft_lens_default, 14, cut[0], "", 0, &edit,
                        &error) == 0);
  CHECK(
    edit.number_count == 2 && edit.numbers[0] == 14 && edit.numbers[1] == 16);
  CHECK(qx_frames_find_slot_or_minus1(&frames->base, 16) >= 0);
  CHECK(frames->base.next_frame_number == 17);
  free(frames);
}

static void test_a_first_detected_index_past_1_keeps_its_offset(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE, 13);
  add_detected_frames(frames, 2, 2);
  CHECK(frames->base.frames[0].number == 14);
  CHECK(frames->base.frames[1].number == 15);
  CHECK(frames->base.next_frame_number == 16);
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE, 1);
  add_detected_frames(frames, 2, 1);
  CHECK(frames->base.frames[0].number == 2);
  CHECK(frames->base.next_frame_number == 3);
  free(frames);
}

static void test_redetect_numbers_new_frames_past_the_first_frame_number(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_edit edit;
  ft_err error = {""};
  char old[4096];
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE, 13);
  add_detected_frames(frames, 1, 2);
  CHECK(ft_format_job(&frames->base, old, sizeof old) > 0);
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE, 13);
  add_detected_frames(frames, 1, 3);
  CHECK(qx_frames_redetect(frames, &ft_lens_default, old, strlen(old), &edit,
                           &error) == 0);
  CHECK(frames->base.frame_count == 3);
  CHECK(frames->base.frames[0].number == 13);
  CHECK(frames->base.frames[1].number == 14);
  CHECK(frames->base.frames[2].number == 16);
  CHECK(frames->base.next_frame_number == 17);
  free(frames);
}

int main(void) {
  test_preview_axes_follow_the_header_ppi();
  load_repo_holders();
  test_every_edit_wants_a_job_first();
  test_an_added_frame_asks_for_its_preview();
  test_a_refusal_says_the_frames_by_their_labels();
  test_a_merge_keeps_the_lower_number_and_drops_the_other();
  test_the_edit_reply_carries_the_numbers_and_the_job();
  test_a_detected_frame_brings_the_film_base();
  test_a_moved_border_survives_preview_again();
  test_preview_again_keeps_a_neighbour_the_moved_border_reaches();
  test_preview_again_keeps_two_moved_borders_that_overlap();
  test_a_border_under_3_mm_survives_preview_again();
  test_frame_dragged_past_3x6x6_width_moves_back_inside();
  test_box_over_the_whole_3x6x6_preview_is_clipped_to_the_holder();
  test_preview_meta_without_a_holder_reads_as_offset_0();
  test_box_dragged_wholly_past_3x6x6_width_moves_back_across();
  test_3x6x6_edit_on_a_meta_without_holder_uses_the_strips();
  test_detected_frames_count_up_from_the_first_frame_number();
  test_a_first_detected_index_past_1_keeps_its_offset();
  test_redetect_numbers_new_frames_past_the_first_frame_number();
  return TEST_DONE();
}
