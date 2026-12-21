/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_frames.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define FRAME_ALONG_MM 36.0
#define FRAME_ACROSS_MM 20.0
#define FIRST_FRAME_AT_MM 10.0
#define GAP_MM 4.0
#define ACROSS_AT_MM 1.0
#define DETECTOR_INDEX 5

static qx_frames* new_strip(void) {
  qx_frames* frames = calloc(1, sizeof *frames);
  qx_frames_begin_strip(frames, "24x217", FT_FILM_NEGATIVE);
  return frames;
}

static void box_at_mm(double along_mm, double along_length_mm, double box[4]) {
  ft_axes axes;
  qx_frames_preview_axes("", 0, &axes);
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

static void test_preview_axes_follow_the_header_ppi(void) {
  static const char AT_266[] = "px=666\nppi=266.6667\nx=2\nbin=12\n";
  static const char AT_525[] = "px=666\nppi=525\nx=2\nbin=12\n";
  ft_axes standard, at_525, at_266;
  qx_frames_preview_axes("", 0, &standard);
  qx_frames_preview_axes(AT_525, strlen(AT_525), &at_525);
  qx_frames_preview_axes(AT_266, strlen(AT_266), &at_266);
  CHECK_NEAR(standard.mm_per_line, 25.4 / 525, 1e-12);
  CHECK_NEAR(at_525.mm_per_line, standard.mm_per_line, 1e-12);
  CHECK_NEAR(at_525.mm_per_pixel, standard.mm_per_pixel, 1e-12);
  CHECK_NEAR(at_266.mm_per_line, 25.4 / 266.6667, 1e-12);
  CHECK_NEAR(at_266.mm_per_pixel, standard.mm_per_pixel * 525 / 266.6667, 1e-9);
}

int main(void) {
  test_preview_axes_follow_the_header_ppi();
  load_repo_holders();
  test_every_edit_wants_a_job_first();
  test_an_added_frame_asks_for_its_preview();
  test_a_merge_keeps_the_lower_number_and_drops_the_other();
  test_the_edit_reply_carries_the_numbers_and_the_job();
  test_a_detected_frame_brings_the_film_base();
  return TEST_DONE();
}
