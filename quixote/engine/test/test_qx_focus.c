/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"
#include "qx_focus.h"
#include "test/ftest.h"

#define SWEEP_PPI 2000
#define SWEEP_BIN 1
#define CROPS_EACH_SIDE 3
#define CROPS (2 * CROPS_EACH_SIDE + 1)
#define PEAK_TOP 0.5
#define FLAT_SCORE 0.3

static qx_focus* new_focus(void) { return calloc(1, sizeof(qx_focus)); }

static int64_t crop_spacing_steps(void) {
  qx_focus* focus = new_focus();
  qx_focus_search_question question = {SWEEP_PPI, SWEEP_BIN, 0, 0, 0, 0, 1};
  qx_focus_search_verdict verdict;
  qx_focus_decide_search(focus, &ft_lens_default, &question, &verdict, NULL);
  free(focus);
  return verdict.crop_spacing_steps;
}

static double peaked_score(int crop) {
  double from_peak = crop - CROPS_EACH_SIDE;
  return PEAK_TOP * exp(-from_peak * from_peak / 4);
}

static void sweep(qx_focus* focus, int64_t step, bool is_flat) {
  for(int crop = 0; crop < CROPS; crop++) {
    double offset = (double)((crop - CROPS_EACH_SIDE) * step);
    CHECK(qx_focus_sweep_add_point(focus, offset,
                                   is_flat ? FLAT_SCORE : peaked_score(crop),
                                   NULL) == 0);
  }
}

static qx_focus_search_verdict decide(const qx_focus* focus) {
  qx_focus_search_question question = {SWEEP_PPI, SWEEP_BIN, 0, 0, 0, 0, 1};
  qx_focus_search_verdict verdict;
  CHECK(qx_focus_decide_search(focus, &ft_lens_default, &question, &verdict,
                               NULL) == 0);
  return verdict;
}

static void test_the_sweep_keeps_its_crops_in_ascending_order(void) {
  qx_focus* focus = new_focus();
  CHECK(qx_focus_sweep_add_point(focus, 30, 0.1, NULL) == 0);
  CHECK(qx_focus_sweep_add_point(focus, -10, 0.2, NULL) == 0);
  CHECK(qx_focus_sweep_add_point(focus, 10, 0.3, NULL) == 0);
  CHECK(focus->sweep_count == 3);
  CHECK(focus->sweep_offsets_ascending_steps[0] == -10);
  CHECK(focus->sweep_offsets_ascending_steps[2] == 30);
  CHECK_NEAR(focus->sweep_sharpness[1], 0.3, 1e-12);
  qx_focus_sweep_reset(focus);
  CHECK(focus->sweep_count == 0);
  free(focus);
}

static void test_the_sweep_refuses_bad_crops_with_the_reason(void) {
  qx_focus* focus = new_focus();
  ft_err error = {""};
  CHECK(qx_focus_sweep_add_point(focus, 1.5, 0.1, &error) == -1);
  CHECK(strcmp(error.message, "sweep: an offset is a whole number") == 0);
  CHECK(qx_focus_sweep_add_point(focus, 4, 0.1, NULL) == 0);
  CHECK(qx_focus_sweep_add_point(focus, 4, 0.2, &error) == -1);
  CHECK(strcmp(error.message, "sweep: an offset twice") == 0);
  for(int crop = 0; crop < QX_FOCUS_SWEEP_CROPS_MAX - 1; crop++)
    CHECK(qx_focus_sweep_add_point(focus, 100 + crop, 0.1, NULL) == 0);
  CHECK(qx_focus_sweep_add_point(focus, 999, 0.1, &error) == -1);
  CHECK(strcmp(error.message, "sweep: too many crops") == 0);
  free(focus);
}

static void test_no_crops_yet_is_no_focus_for_lack_of_score(void) {
  qx_focus* focus = new_focus();
  qx_focus_search_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_SEARCH_NONE);
  CHECK(verdict.why_no_focus == FT_SEARCH_WHY_SCORE);
  free(focus);
}

static void test_one_crop_asks_for_the_next_one_a_step_away(void) {
  qx_focus* focus = new_focus();
  int64_t step = crop_spacing_steps();
  CHECK(qx_focus_sweep_add_point(focus, 0, PEAK_TOP, NULL) == 0);
  qx_focus_search_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_SEARCH_NEXT);
  CHECK(llabs(verdict.next_crop_offset_steps) == step);
  free(focus);
}

static void test_a_peaked_sweep_finds_focus_at_the_peak(void) {
  qx_focus* focus = new_focus();
  sweep(focus, crop_spacing_steps(), false);
  qx_focus_search_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_SEARCH_DONE);
  CHECK_NEAR(verdict.peak_steps, 0, 1);
  CHECK(verdict.crop_count == CROPS);
  free(focus);
}

static void test_a_flat_sweep_is_no_focus_because_flat(void) {
  qx_focus* focus = new_focus();
  sweep(focus, crop_spacing_steps(), true);
  qx_focus_search_verdict verdict = decide(focus);
  CHECK(verdict.outcome == FT_SEARCH_NONE);
  CHECK(verdict.why_no_focus == FT_SEARCH_WHY_FLAT);
  free(focus);
}

static void test_a_bad_search_question_is_refused(void) {
  qx_focus* focus = new_focus();
  qx_focus_search_question question = {0, SWEEP_BIN, 0, 0, 0, 0, 1};
  qx_focus_search_verdict verdict;
  ft_err error = {""};
  CHECK(qx_focus_decide_search(focus, &ft_lens_default, &question, &verdict,
                               &error) == -1);
  CHECK(strcmp(error.message,
               "search: ppi, bin, centre, width, reference, typical") == 0);
  free(focus);
}

static qx_focus_after_verdict check_after(const qx_focus* focus,
                                          double window_offset_steps,
                                          double window_score) {
  qx_focus_after_question question = {SWEEP_PPI, SWEEP_BIN, window_offset_steps,
                                      window_score};
  qx_focus_after_verdict verdict;
  CHECK(qx_focus_check_after_scan(focus, &ft_lens_default, &question, &verdict,
                                  NULL) == 0);
  return verdict;
}

static void test_a_window_scanned_at_the_peak_passes(void) {
  qx_focus* focus = new_focus();
  sweep(focus, crop_spacing_steps(), false);
  qx_focus_after_verdict verdict = check_after(focus, 0, PEAK_TOP);
  CHECK(verdict.has_peak);
  CHECK(!verdict.is_soft);
  CHECK_NEAR(verdict.off_steps, 0, 1);
  free(focus);
}

static void test_a_window_scanned_far_from_the_peak_is_soft(void) {
  qx_focus* focus = new_focus();
  int64_t step = crop_spacing_steps();
  sweep(focus, step, false);
  qx_focus_after_verdict verdict = check_after(
    focus, (double)(CROPS_EACH_SIDE * step), peaked_score(CROPS - 1));
  CHECK(verdict.has_peak);
  CHECK(verdict.is_soft);
  CHECK(verdict.off_steps > verdict.dof95_steps / 2);
  free(focus);
}

static void test_no_sweep_gives_no_after_peak(void) {
  qx_focus* focus = new_focus();
  qx_focus_after_verdict verdict = check_after(focus, 0, PEAK_TOP);
  CHECK(!verdict.has_peak);
  free(focus);
}

static void test_the_search_reply_is_the_json_the_page_reads(void) {
  qx_focus_search_verdict verdict;
  qx_out reply = {NULL, 0, 0};
  char expected[256];
  memset(&verdict, 0, sizeof verdict);
  verdict.outcome = FT_SEARCH_NONE;
  verdict.why_no_focus = FT_SEARCH_WHY_REACH;
  verdict.crop_spacing_steps = 1700;
  snprintf(verdict.stats, sizeof verdict.stats, "sharp=0:0.5000");
  snprintf(expected, sizeof expected,
           "{\"none\":\"%s\",\"edge\":1,\"step\":1700,"
           "\"stats\":\"sharp=0:0.5000\"}",
           ft_describe_search_why(FT_SEARCH_WHY_REACH));
  CHECK(qx_focus_reply_search_verdict(&reply, &verdict, NULL) == 0);
  CHECK(reply.length == strlen(expected));
  CHECK(memcmp(reply.bytes, expected, reply.length) == 0);
  qx_out_free(&reply);
}

static void test_calibration_on_an_empty_map_has_no_results(void) {
  qx_focus* focus = new_focus();
  qx_focus_calibration_verdict verdict;
  ft_err error = {""};
  CHECK(qx_focus_judge_calibration(focus, &ft_lens_default, SWEEP_PPI,
                                   SWEEP_BIN, &verdict, NULL) == 0);
  CHECK(verdict.bucket == ft_get_focusmap_bucket(SWEEP_PPI, SWEEP_BIN));
  CHECK(verdict.result_count == 0);
  CHECK(qx_focus_judge_calibration(focus, &ft_lens_default, SWEEP_PPI, 0,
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

static window_case make_window_case(int32_t group) {
  window_case c;
  memset(&c, 0, sizeof c);
  c.plan = calloc(1, sizeof *c.plan);
  c.plan->frame_count = 1;
  c.plan->frames[0].number = FRAME_NUMBER;
  c.plan->frames[0].is_included = true;
  c.plan->frames[0].share_group_or_0 = 1;
  c.plan->frames[0].along_start_mm = FRAME_ALONG_START_MM;
  c.plan->frames[0].along_length_mm = FRAME_ALONG_LENGTH_MM;
  c.plan->frames[0].across_start_mm = FRAME_ACROSS_START_MM;
  c.plan->frames[0].across_width_mm = FRAME_ACROSS_WIDTH_MM;
  c.request.ppi = SWEEP_PPI;
  c.request.w_mm = WINDOW_WIDTH_MM;
  c.request.bin_or_0_fastest = SWEEP_BIN;
  c.question.plan = c.plan;
  c.question.group = group;
  c.question.step = crop_spacing_steps();
  c.question.bucket = ft_get_focusmap_bucket(SWEEP_PPI, SWEEP_BIN);
  c.question.scale = SWEEP_PPI * SWEEP_BIN;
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
  qx_focus_search_start start =
    qx_focus_plan_search(focus, &c.question, &after);
  CHECK_NEAR(start.reference, FOUND_TOP, 1e-12);
  CHECK(start.crop_count >= 1 && start.crop_count <= 2);
  qx_out_free(&reply);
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

static void test_strip_focus_refuses_a_bad_result(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  ft_err error = {""};
  CHECK(qx_focus_strip_put(focus, 0, 1, 1, 0, 0, &reply, &error) == -1);
  CHECK(strcmp(error.message,
               "strip focus: frame, band, bucket, offset, top") == 0);
  CHECK(reply.length == 0);
  free(focus);
}

static void test_the_focus_map_needs_a_holder_before_it_records(void) {
  qx_focus* focus = new_focus();
  qx_out reply = {NULL, 0, 0};
  qx_focus_peak_result peak = {
    ft_get_focusmap_bucket(SWEEP_PPI, SWEEP_BIN), 5, 3, 1, 1, 0.5, 20261206};
  ft_err error = {""};
  CHECK(!qx_focus_has_holder(focus));
  CHECK(qx_focus_record_peak(focus, &peak, &reply, &error) == -1);
  CHECK(strcmp(error.message, "focus map: no holder picked") == 0);
  CHECK(qx_focus_use_holder(focus, "not-a-holder", &error) == -1);
  CHECK(strcmp(error.message, "focus map: not a holder type") == 0);
  CHECK(qx_focus_use_holder(focus, ft_get_holder_at(0)->type_id, NULL) == 0);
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
  CHECK(qx_focus_use_holder(focus, ft_get_holder_at(0)->type_id, NULL) == 0);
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

int main(void) {
  test_the_sweep_keeps_its_crops_in_ascending_order();
  test_the_sweep_refuses_bad_crops_with_the_reason();
  test_no_crops_yet_is_no_focus_for_lack_of_score();
  test_one_crop_asks_for_the_next_one_a_step_away();
  test_a_peaked_sweep_finds_focus_at_the_peak();
  test_a_flat_sweep_is_no_focus_because_flat();
  test_a_bad_search_question_is_refused();
  test_a_window_scanned_at_the_peak_passes();
  test_a_window_scanned_far_from_the_peak_is_soft();
  test_no_sweep_gives_no_after_peak();
  test_the_search_reply_is_the_json_the_page_reads();
  test_calibration_on_an_empty_map_has_no_results();
  test_a_window_with_a_frame_gets_a_band_in_the_frame();
  test_a_window_without_its_frames_has_no_band();
  test_a_frame_focused_on_this_strip_moves_the_window_offset();
  test_strip_focus_text_reads_back_the_same_frames();
  test_strip_focus_refuses_a_bad_result();
  test_the_focus_map_needs_a_holder_before_it_records();
  test_an_empty_map_knows_no_unknown_holders();
  test_the_edge_check_needs_a_holder_and_a_begin();
  return TEST_DONE();
}
