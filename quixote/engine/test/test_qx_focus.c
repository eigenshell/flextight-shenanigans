/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"
#include "ft_scan_plan.h"
#include "ft_scan_request.h"
#include "qx_focus.h"
#include "test/ftest.h"
#include "test/holders_from_repo.h"

#define PROBE_PPI 2000
#define PROBE_BIN 1
#define CROPS_EACH_SIDE 3
#define CROPS (2 * CROPS_EACH_SIDE + 1)
#define PEAK_TOP 0.5
#define FLAT_SCORE 0.3

static qx_focus* new_focus(void) { return calloc(1, sizeof(qx_focus)); }

static int64_t crop_spacing_steps(void) {
  qx_focus* focus = new_focus();
  qx_focus_probe_question question = {PROBE_PPI, PROBE_BIN, 0, 0, 0, 1};
  qx_focus_probe_verdict verdict;
  qx_focus_judge_probe(focus, &ft_lens_default, &question, &verdict, NULL);
  free(focus);
  return verdict.crop_spacing_steps;
}

static double peaked_score(int crop) {
  double from_peak = crop - CROPS_EACH_SIDE;
  return PEAK_TOP * exp(-from_peak * from_peak / 4);
}

static void probe(qx_focus* focus, int64_t step, bool is_flat) {
  for(int crop = 0; crop < CROPS; crop++) {
    double offset = (double)((crop - CROPS_EACH_SIDE) * step);
    CHECK(qx_focus_probe_add_crop(focus, offset,
                                  is_flat ? FLAT_SCORE : peaked_score(crop),
                                  NULL) == 0);
  }
}

static qx_focus_probe_verdict decide(const qx_focus* focus) {
  qx_focus_probe_question question = {PROBE_PPI, PROBE_BIN, 0, 0, 0, 1};
  qx_focus_probe_verdict verdict;
  CHECK(qx_focus_judge_probe(focus, &ft_lens_default, &question, &verdict,
                             NULL) == 0);
  return verdict;
}

static void test_the_probe_keeps_its_crops_in_ascending_order(void) {
  qx_focus* focus = new_focus();
  CHECK(qx_focus_probe_add_crop(focus, 30, 0.1, NULL) == 0);
  CHECK(qx_focus_probe_add_crop(focus, -10, 0.2, NULL) == 0);
  CHECK(qx_focus_probe_add_crop(focus, 10, 0.3, NULL) == 0);
  CHECK(focus->probe_crop_count == 3);
  CHECK(focus->probe_offsets_ascending_steps[0] == -10);
  CHECK(focus->probe_offsets_ascending_steps[2] == 30);
  CHECK_NEAR(focus->probe_sharpness[1], 0.3, 1e-12);
  qx_focus_probe_reset(focus);
  CHECK(focus->probe_crop_count == 0);
  free(focus);
}

static void test_the_probe_refuses_bad_crops_with_the_reason(void) {
  qx_focus* focus = new_focus();
  ft_err error = {""};
  CHECK(qx_focus_probe_add_crop(focus, 1.5, 0.1, &error) == -1);
  CHECK(strcmp(error.message, "focus probe: an offset is a whole number") == 0);
  CHECK(qx_focus_probe_add_crop(focus, 4, 0.1, NULL) == 0);
  CHECK(qx_focus_probe_add_crop(focus, 4, 0.2, &error) == -1);
  CHECK(strcmp(error.message, "focus probe: an offset twice") == 0);
  for(int crop = 0; crop < QX_FOCUS_PROBE_CROPS_MAX - 1; crop++)
    CHECK(qx_focus_probe_add_crop(focus, 100 + crop, 0.1, NULL) == 0);
  CHECK(qx_focus_probe_add_crop(focus, 999, 0.1, &error) == -1);
  CHECK(strcmp(error.message, "focus probe: too many crops") == 0);
  free(focus);
}

static void test_no_crops_yet_is_no_focus_for_lack_of_score(void) {
  qx_focus* focus = new_focus();
  qx_focus_probe_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_PROBE_NONE);
  CHECK(verdict.why_no_focus == FT_PROBE_WHY_SCORE);
  free(focus);
}

static void test_one_crop_asks_for_the_next_one_a_step_away(void) {
  qx_focus* focus = new_focus();
  int64_t step = crop_spacing_steps();
  CHECK(qx_focus_probe_add_crop(focus, 0, PEAK_TOP, NULL) == 0);
  qx_focus_probe_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_PROBE_NEXT);
  CHECK(llabs(verdict.next_crop_offset_steps) == step);
  free(focus);
}

static void test_a_peaked_probe_finds_focus_at_the_peak(void) {
  qx_focus* focus = new_focus();
  probe(focus, crop_spacing_steps(), false);
  qx_focus_probe_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_PROBE_DONE);
  CHECK_NEAR(verdict.peak_steps, 0, 1);
  CHECK(verdict.crop_count == CROPS);
  free(focus);
}

static void test_a_flat_probe_is_no_focus_because_flat(void) {
  qx_focus* focus = new_focus();
  probe(focus, crop_spacing_steps(), true);
  qx_focus_probe_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_PROBE_NONE);
  CHECK(verdict.why_no_focus == FT_PROBE_WHY_FLAT);
  free(focus);
}

static void test_a_bad_probe_question_is_refused(void) {
  qx_focus* focus = new_focus();
  qx_focus_probe_question question = {0, PROBE_BIN, 0, 0, 0, 1};
  qx_focus_probe_verdict verdict;
  ft_err error = {""};
  CHECK(qx_focus_judge_probe(focus, &ft_lens_default, &question, &verdict,
                             &error) == -1);
  CHECK(strcmp(error.message,
               "focus probe: ppi, bin, centre, width, reference") == 0);
  free(focus);
}

static void test_the_probe_reply_is_the_json_the_page_reads(void) {
  qx_focus_probe_verdict verdict;
  qx_out reply = {NULL, 0, 0};
  char expected[256];
  memset(&verdict, 0, sizeof verdict);
  verdict.outcome = FT_PROBE_NONE;
  verdict.why_no_focus = FT_PROBE_WHY_REACH;
  verdict.crop_spacing_steps = 1700;
  snprintf(expected, sizeof expected,
           "{\"none\":\"%s\",\"edge\":1,\"step\":1700}",
           ft_describe_probe_why(FT_PROBE_WHY_REACH));
  CHECK(qx_focus_reply_probe_verdict(&reply, &verdict, NULL) == 0);
  CHECK(reply.length == strlen(expected));
  CHECK(memcmp(reply.bytes, expected, reply.length) == 0);
  qx_out_free(&reply);
}

static void test_a_found_peak_replies_its_curve_for_the_after_scan_ratio(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  probe(focus, crop_spacing_steps(), false);
  qx_focus_probe_verdict verdict = decide(focus);
  CHECK(verdict.curve_k > 0);
  CHECK(qx_focus_reply_probe_verdict(&reply, &verdict, NULL) == 0);
  CHECK(reply.length > 0 && strstr((const char*)reply.bytes, "\"k\":") != NULL);
  qx_out_free(&reply);
  free(focus);
}

static void test_calibration_on_an_empty_map_has_no_results(void) {
  qx_focus* focus = new_focus();
  qx_focus_calibration_verdict verdict;
  ft_err error = {""};
  CHECK(qx_focus_judge_calibration(focus, &ft_lens_default, PROBE_PPI,
                                   PROBE_BIN, &verdict, NULL) == 0);
  CHECK(verdict.bucket == ft_get_focusmap_bucket(PROBE_PPI, PROBE_BIN));
  CHECK(verdict.result_count == 0);
  CHECK(qx_focus_judge_calibration(focus, &ft_lens_default, PROBE_PPI, 0,
                                   &verdict, &error) == -1);
  CHECK(strcmp(error.message, "calibration: ppi and bin") == 0);
  free(focus);
}

typedef struct window_case {
  ft_job* plan;
  ft_crop_request request;
  qx_focus_window_question question;
  qx_strip_view no_strip;
} window_case;

#define FRAME_NUMBER 3
#define FRAME_ALONG_START_MM 10.0
#define FRAME_ALONG_LENGTH_MM 36.0
#define FRAME_MIDDLE_MM (FRAME_ALONG_START_MM + FRAME_ALONG_LENGTH_MM / 2)
#define FRAME_ACROSS_START_MM 2.0
#define FRAME_ACROSS_WIDTH_MM 24.0
#define WINDOW_WIDTH_MM 30.0

static window_case make_window_case(int32_t scan) {
  window_case c;
  memset(&c, 0, sizeof c);
  c.plan = calloc(1, sizeof *c.plan);
  c.plan->frame_count = 1;
  c.plan->frames[0].number = FRAME_NUMBER;
  c.plan->frames[0].is_included = true;
  c.plan->frames[0].scan_or_0 = 1;
  c.plan->frames[0].along_start_mm = FRAME_ALONG_START_MM;
  c.plan->frames[0].along_length_mm = FRAME_ALONG_LENGTH_MM;
  c.plan->frames[0].across_start_mm = FRAME_ACROSS_START_MM;
  c.plan->frames[0].across_width_mm = FRAME_ACROSS_WIDTH_MM;
  c.request.ppi = PROBE_PPI;
  c.request.w_mm = WINDOW_WIDTH_MM;
  c.request.bin_or_0_fastest = PROBE_BIN;
  c.question.plan = c.plan;
  c.question.scan = scan;
  c.question.step = crop_spacing_steps();
  c.question.bucket = ft_get_focusmap_bucket(PROBE_PPI, PROBE_BIN);
  c.question.scale = PROBE_PPI * PROBE_BIN;
  return c;
}

static qx_focus_window_verdict judge(const qx_focus* focus, window_case* c) {
  c->question.request = &c->request;
  return qx_focus_judge_window(focus, &ft_lens_default, &c->no_strip,
                               &c->question);
}

static void test_a_window_with_a_frame_gets_a_band_in_the_frame(void) {
  qx_focus* focus = new_focus();
  window_case c = make_window_case(1);
  qx_focus_window_verdict verdict = judge(focus, &c);
  CHECK(verdict.has_band);
  CHECK(verdict.frame == FRAME_NUMBER);
  CHECK_NEAR(verdict.band_mm, FRAME_MIDDLE_MM, 1e-9);
  CHECK_NEAR(verdict.crop_mm[0], FRAME_ACROSS_START_MM, 1e-9);
  CHECK_NEAR(verdict.crop_mm[2], FRAME_ACROSS_WIDTH_MM, 1e-9);
  CHECK(verdict.offset_steps == verdict.base_steps);
  CHECK(!verdict.is_map_trusted);
  free(c.plan);
  free(focus);
}

static void test_a_window_without_its_frames_has_no_band(void) {
  qx_focus* focus = new_focus();
  window_case c = make_window_case(2);
  qx_focus_window_verdict verdict = judge(focus, &c);
  CHECK(!verdict.has_band);
  CHECK(verdict.offset_steps == verdict.base_steps);
  CHECK(!verdict.is_map_trusted);
  free(c.plan);
  free(focus);
}

#define FOUND_OFFSET_STEPS 120
#define FOUND_TOP 0.4

static void test_a_frame_focused_on_this_strip_moves_the_window_offset(void) {
  qx_focus* focus = new_focus();
  window_case c = make_window_case(1);
  qx_out reply = {NULL, 0, 0};
  qx_focus_window_verdict before = judge(focus, &c);
  CHECK(qx_focus_strip_put(focus, FRAME_NUMBER, FRAME_MIDDLE_MM,
                           c.question.bucket,
                           before.base_steps + FOUND_OFFSET_STEPS, FOUND_TOP,
                           &reply, NULL) == 0);
  qx_focus_window_verdict after = judge(focus, &c);
  CHECK(after.offset_steps == after.base_steps + FOUND_OFFSET_STEPS);
  CHECK(after.lean == 1);
  qx_focus_probe_start start = qx_focus_plan_probe(focus, &c.question, &after);
  CHECK_NEAR(start.reference, FOUND_TOP, 1e-12);
  CHECK(start.crop_count >= 1 && start.crop_count <= 2);
  qx_out_free(&reply);
  free(c.plan);
  free(focus);
}

static void put_focus_of_frame(qx_focus* focus, int32_t frame, double band_mm,
                               int32_t bucket, double offset_steps) {
  qx_out reply = {NULL, 0, 0};
  CHECK(qx_focus_strip_put(focus, frame, band_mm, bucket, offset_steps,
                           FOUND_TOP, &reply, NULL) == 0);
  qx_out_free(&reply);
}

static void test_a_window_names_the_frames_its_start_was_taken_from(void) {
  qx_focus* focus = new_focus();
  window_case c = make_window_case(1);
  int32_t bucket = c.question.bucket;
  qx_focus_window_verdict none = judge(focus, &c);
  CHECK(none.offset_from_or_null == NULL && none.lean_from_or_null == NULL);

  put_focus_of_frame(focus, 1, FRAME_MIDDLE_MM - 80, bucket, 10);
  qx_focus_window_verdict one = judge(focus, &c);
  CHECK(one.offset_from_or_null->frame_number == 1);
  CHECK(one.lean_from_or_null == NULL);

  put_focus_of_frame(focus, 2, FRAME_MIDDLE_MM - 40, bucket, 30);
  put_focus_of_frame(focus, 7, FRAME_MIDDLE_MM + 120, bucket, 50);
  qx_focus_window_verdict two = judge(focus, &c);
  CHECK(two.offset_from_or_null->frame_number == 2);
  CHECK(two.offset_from_or_null->focus_offset_steps == 30);
  CHECK(two.lean_from_or_null->frame_number == 1);
  free(c.plan);
  free(focus);
}

static void test_a_frame_at_the_same_place_gives_no_lean(void) {
  qx_focus* focus = new_focus();
  window_case c = make_window_case(1);
  put_focus_of_frame(focus, 1, FRAME_MIDDLE_MM - 40, c.question.bucket, 10);
  put_focus_of_frame(focus, 2, FRAME_MIDDLE_MM - 40, c.question.bucket, 30);
  qx_focus_window_verdict verdict = judge(focus, &c);
  CHECK(verdict.offset_from_or_null->frame_number == 1);
  CHECK(verdict.lean_from_or_null == NULL);
  free(c.plan);
  free(focus);
}

static void test_strip_focus_text_reads_back_the_same_frames(void) {
  qx_focus* written = new_focus();
  qx_focus* read = new_focus();
  qx_out reply = {NULL, 0, 0};
  CHECK(qx_focus_strip_put(written, 2, 14.5, 7, 33.4, 0.25, &reply, NULL) == 0);
  CHECK(qx_focus_strip_put(written, 5, 60.25, 7, -12, 0.5, &reply, NULL) == 0);
  CHECK(qx_focus_strip_load(read, (const char*)reply.bytes, reply.length) == 2);
  CHECK(read->strip_frames[1].frame_number == 5);
  CHECK_NEAR(read->strip_frames[1].band_middle_along_mm, 60.25, 1e-3);
  CHECK(read->strip_frames[0].focus_offset_steps == 33);
  CHECK_NEAR(read->strip_frames[1].in_focus_score, 0.5, 1e-6);
  qx_out_free(&reply);
  free(written);
  free(read);
}

static void test_strip_focus_text_keeps_the_films_shift(void) {
  qx_focus* written = new_focus();
  qx_focus* read = new_focus();
  qx_out reply = {NULL, 0, 0};
  CHECK(qx_focus_put_film_shift(written, 1.276, &reply, NULL) == 0);
  CHECK(qx_focus_strip_put(written, 2, 14.5, 7, 33.4, 0.25, &reply, NULL) == 0);
  CHECK(qx_focus_strip_load(read, (const char*)reply.bytes, reply.length) == 1);
  CHECK_NEAR(read->film_shift_mm, 1.276, 1e-9);
  CHECK(qx_focus_strip_load(read, "", 0) == 0 && read->film_shift_mm == 0);
  CHECK(qx_focus_put_film_shift(written, NAN, &reply, NULL) == -1);
  CHECK(written->film_shift_mm == 1.276);
  qx_out_free(&reply);
  free(written);
  free(read);
}

static void test_a_single_pass_always_reads_focus_three_times(void) {
  window_case c = make_window_case(1);
  c.plan->frames[0].has_focus_probe_before_window = true;
  c.question.request = &c.request;
  qx_focus* focus = new_focus();
  qx_focus_scan_verdict before = qx_focus_judge_scan(
    focus, &ft_lens_default, &c.no_strip, c.plan, 1, &c.request, 3460);
  focus->is_single_pass = true;
  qx_focus_scan_verdict judged = qx_focus_judge_scan(
    focus, &ft_lens_default, &c.no_strip, c.plan, 1, &c.request, 3460);
  CHECK(before.probe.crop_count == 2);
  CHECK(judged.is_probe && judged.probe.crop_count == 3);
  CHECK(judged.step >= 1200 && judged.step >= before.step);
  CHECK(judged.probe.crop_offsets_steps[1] == judged.window.offset_steps);
  CHECK(judged.probe.crop_offsets_steps[0] ==
        judged.window.offset_steps + judged.step);
  free(c.plan);
  free(focus);
}

static void test_strip_focus_refuses_a_bad_result(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  ft_err error = {""};
  CHECK(qx_focus_strip_put(focus, 0, 1, 1, 0, 0, &reply, &error) == -1);
  CHECK(strcmp(error.message,
               "strip focus: frame, band, bucket, offset, top") == 0);
  CHECK(qx_focus_strip_put(focus, 1, 1, 1, 1e30, 0, &reply, &error) == -1);
  CHECK(reply.length == 0);
  free(focus);
}

static void test_strip_focus_text_skips_numbers_no_frame_can_hold(void) {
  static const char text[] =
    "frame 1 = 10.0 1e30 nan 0.5\n"
    "frame 2 = 10.0 nan 5 0.5\n"
    "frame 3 = 10.0 7 1e30 0.5\n"
    "frame 4 = 10.0 7 inf 0.5\n"
    "frame 5 = 10.0 0 5 0.5\n"
    "frame 6 = 10.0 7 5 nan\n"
    "frame 7 = 10.0 7 -5 0.5\n";
  qx_focus* read = new_focus();
  CHECK(qx_focus_strip_load(read, text, sizeof text - 1) == 1);
  CHECK(read->strip_frames[0].frame_number == 7);
  CHECK(read->strip_frames[0].scale_bucket == 7);
  CHECK(read->strip_frames[0].focus_offset_steps == -5);
  free(read);
}

static void test_the_focus_map_needs_a_holder_before_it_records(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  qx_focus_peak_result peak = {
    ft_get_focusmap_bucket(PROBE_PPI, PROBE_BIN), 5, 3, 1, 1, 0.5, 20261206};
  ft_err error = {""};
  CHECK(!qx_focus_has_holder(focus));
  CHECK(qx_focus_record_peak(focus, &peak, &reply, &error) == -1);
  CHECK(strcmp(error.message, "focus map: no holder picked") == 0);
  CHECK(qx_focus_use_holder(focus, "not-a-holder", &error) == -1);
  CHECK(strcmp(error.message, "focus map: not a holder type") == 0);
  CHECK(qx_focus_use_holder(focus, ft_get_holder_id_at(0), NULL) == 0);
  CHECK(qx_focus_has_holder(focus));
  CHECK(qx_focus_record_peak(focus, &peak, &reply, NULL) == 0);
  CHECK(reply.length > 0);
  CHECK(focus->map.trust_count == 1);
  qx_out_free(&reply);
  free(focus);
}

static void test_an_empty_map_knows_no_unknown_holders(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  CHECK(qx_focus_map_load(focus, NULL, 0, NULL) == 0);
  CHECK(qx_focus_reply_unknown_holders(focus, &reply, NULL) == 0);
  CHECK(reply.length == 2 && memcmp(reply.bytes, "[]", 2) == 0);
  qx_out_free(&reply);
  free(focus);
}

static void test_the_edge_check_needs_a_holder_and_a_begin(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  qx_focus_edge_window window = {1, NULL, 0, 64, 2000, 0, NULL};
  ft_err error = {""};
  CHECK(qx_focus_edge_begin(focus, &window, &error) == -1);
  CHECK(strcmp(error.message, "edge check: no holder picked") == 0);
  CHECK(qx_focus_use_holder(focus, ft_get_holder_id_at(0), NULL) == 0);
  window.pixels_per_line = 4;
  CHECK(qx_focus_edge_begin(focus, &window, &error) == -1);
  CHECK(strcmp(error.message,
               "edge check: the window's .txt has no px or ppi") == 0);
  CHECK(qx_focus_edge_add_lines(focus, NULL, 0, &reply, &error) == -1);
  CHECK(strcmp(error.message, "edge check: not begun") == 0);
  CHECK(qx_focus_edge_join(focus, true, &reply, &error) == -1);
  qx_focus_free(focus);
  qx_focus_free(focus);
  free(focus);
}

static void test_3x6x6_focus_crop_lies_inside_the_frame(void) {
  static ft_job job;
  const ft_holder* holder = ft_find_holder("3x6x6");
  double target_pixels[1] = {FT_6MP_LONG_SIDE_PIXELS};
  ft_crop_request request;
  qx_strip_view no_strip;
  ft_err error = {""};
  qx_focus* focus = new_focus();
  memset(&job, 0, sizeof job);
  memset(&no_strip, 0, sizeof no_strip);
  strcpy(job.holder_type, "3x6x6");
  job.frame_count = 1;
  job.frames[0].number = 1;
  job.frames[0].type = FT_FRAME_USER_EDITED;
  job.frames[0].along_start_mm = 10;
  job.frames[0].along_length_mm = 56;
  job.frames[0].across_start_mm = 0.8;
  job.frames[0].across_width_mm = 56;
  CHECK(ft_plan_scans(&job, target_pixels, false, &ft_lens_default, holder,
                      &error) == 1);
  CHECK(ft_validate_job(&job, &ft_lens_default, &error) == 0);
  CHECK(ft_make_scan_request(&job, holder, 1, FT_DEFAULT_CCD_CENTRE_PIXEL,
                             &request) == 0);
  qx_focus_scan_verdict judged =
    qx_focus_judge_scan(focus, &ft_lens_default, &no_strip, &job, 1, &request,
                        (int64_t)request.ppi);
  CHECK(judged.window.has_band);
  double low = judged.window.crop_mm[0];
  double high = low + judged.window.crop_mm[2];
  CHECK(low >= 0.8 && high <= 56.8);
  CHECK(low >= request.x_mm && high <= request.x_mm + request.w_mm);
  free(focus);
}

int main(void) {
  load_repo_holders();
  test_the_probe_keeps_its_crops_in_ascending_order();
  test_the_probe_refuses_bad_crops_with_the_reason();
  test_no_crops_yet_is_no_focus_for_lack_of_score();
  test_one_crop_asks_for_the_next_one_a_step_away();
  test_a_peaked_probe_finds_focus_at_the_peak();
  test_a_flat_probe_is_no_focus_because_flat();
  test_a_bad_probe_question_is_refused();
  test_the_probe_reply_is_the_json_the_page_reads();
  test_a_found_peak_replies_its_curve_for_the_after_scan_ratio();
  test_calibration_on_an_empty_map_has_no_results();
  test_a_window_with_a_frame_gets_a_band_in_the_frame();
  test_a_window_without_its_frames_has_no_band();
  test_a_frame_focused_on_this_strip_moves_the_window_offset();
  test_a_window_names_the_frames_its_start_was_taken_from();
  test_a_frame_at_the_same_place_gives_no_lean();
  test_strip_focus_text_reads_back_the_same_frames();
  test_strip_focus_text_keeps_the_films_shift();
  test_a_single_pass_always_reads_focus_three_times();
  test_strip_focus_refuses_a_bad_result();
  test_strip_focus_text_skips_numbers_no_frame_can_hold();
  test_the_focus_map_needs_a_holder_before_it_records();
  test_an_empty_map_knows_no_unknown_holders();
  test_the_edge_check_needs_a_holder_and_a_begin();
  test_3x6x6_focus_crop_lies_inside_the_frame();
  return TEST_DONE();
}
