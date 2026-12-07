/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_plan.h"
#include "test/ftest.h"

static int is_text_and_free_it(char* text, const char* want) {
  int same = text != NULL && strcmp(text, want) == 0;
  if(same == 0) fprintf(stderr, "said %s\nwant %s\n", text, want);
  free(text);
  return same;
}

static void test_round_is_js_math_round_halves_up_and_keeps_minus_zero(void) {
  CHECK(qx_plan_js_math_round(2.5) == 3);
  CHECK(qx_plan_js_math_round(-2.5) == -2);
  CHECK(qx_plan_js_math_round(-0.4) == 0 &&
        signbit(qx_plan_js_math_round(-0.4)));
  CHECK(qx_plan_js_math_round(0.49999999999999994) == 0);
}

static void test_to_int32_is_js_toint32_truncating_wrapping_nan_to_0(void) {
  CHECK(qx_plan_js_to_int32(3.9) == 3);
  CHECK(qx_plan_js_to_int32(-3.9) == -3);
  CHECK(qx_plan_js_to_int32(NAN) == 0);
  CHECK(qx_plan_js_to_int32(4294967297.0) == 1);
}

static const int32_t JOB_FRAMES[] = {1, 2, 3};

static const char SIZES_SPEC[] =
  "{\"planned\":[1,3],\"some\":1,"
  "\"ppi\":{\"3\":3200},\"scan_ppi\":1730,"
  "\"px\":[[1730,2450],[3200,4500]],\"peek\":{\"2\":1,\"3\":null},"
  "\"peek_on\":0,\"fastest\":{\"3\":1,\"2\":0},\"hdr\":{\"1\":1}}";

static void test_a_planned_frame_takes_the_px_of_its_ppi_else_the_scans(void) {
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES, 3,
                           &sizes, NULL) == 0);
  CHECK(sizes.count == 3 && sizes.is_empty == false);
  CHECK(sizes.share_long_side_px_or_0_unplanned[0] == 2450 &&
        sizes.share_long_side_px_or_0_unplanned[1] == 0 &&
        sizes.share_long_side_px_or_0_unplanned[2] == 4500);
  qx_plan_sizes_free(&sizes);
}

static void test_a_frames_peek_is_its_own_else_peek_on(void) {
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES, 3,
                           &sizes, NULL) == 0);
  CHECK(sizes.focus_peek_before_window[0] == 0 &&
        sizes.focus_peek_before_window[1] == 1 &&
        sizes.focus_peek_before_window[2] == 0);
  qx_plan_sizes_free(&sizes);
}

static void test_a_frame_wants_hdr_only_when_its_own_says_so(void) {
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES, 3,
                           &sizes, NULL) == 0);
  CHECK(sizes.wants_hdr[0] == 1 &&
        sizes.wants_hdr[1] == 0 &&
        sizes.wants_hdr[2] == 0);
  qx_plan_sizes_free(&sizes);
}

static void test_a_frame_is_fastest_only_when_its_own_says_so(void) {
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES, 3,
                           &sizes, NULL) == 0);
  CHECK(sizes.speed_over_dmax[0] == 0 &&
        sizes.speed_over_dmax[1] == 0 &&
        sizes.speed_over_dmax[2] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_sizes_follow_the_jobs_frame_numbers_in_any_order(void) {
  static const int32_t JOB_FRAMES_SHUFFLED[] = {3, 1, 2};
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES_SHUFFLED,
                           3, &sizes, NULL) == 0);
  CHECK(sizes.count == 3);
  CHECK(sizes.share_long_side_px_or_0_unplanned[0] == 4500 &&
        sizes.share_long_side_px_or_0_unplanned[1] == 2450 &&
        sizes.share_long_side_px_or_0_unplanned[2] == 0);
  CHECK(sizes.focus_peek_before_window[0] == 0 &&
        sizes.focus_peek_before_window[1] == 0 &&
        sizes.focus_peek_before_window[2] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_some_asked_and_no_px_above_0_is_nothing_to_plan(void) {
  static const char NO_PX_FOR_THE_PPI[] =
    "{\"planned\":[1],\"some\":1,\"ppi\":{},"
    "\"scan_ppi\":999,\"px\":[[1730,2450]],\"peek\":{},\"peek_on\":1}";
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(NO_PX_FOR_THE_PPI, strlen(NO_PX_FOR_THE_PPI),
                           JOB_FRAMES, 1, &sizes, NULL) == 0);
  CHECK(sizes.is_empty &&
        sizes.share_long_side_px_or_0_unplanned[0] == 0 &&
        sizes.focus_peek_before_window[0] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_dofs_list_each_frame_in_a_window_group_not_0(void) {
  static const char JOB[] =
    "{\"frames\":[{\"n\":1,\"group\":1,\"dof\":37},"
    "{\"n\":2,\"group\":0,\"dof\":12},{\"n\":12,\"group\":2,\"dof\":0}]}";
  CHECK(is_text_and_free_it(qx_plan_dofs(JOB, strlen(JOB), NULL),
                            "{\"1\":37,\"12\":0}"));
}

#define SWEEP_WINDOW_TASK_FROM_FTW_TASKS                                  \
  "{\"task\":{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"w01.02_"      \
  "h0badf00d\",\"window\":{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"ppi\":1730," \
  "\"bin\":2},\"focus\":{\"offset\":-5},\"frames\":[1,2]},"               \
  "\"name\":\"w01.02_h0badf00d\",\"keys\":\"k\",\"source\":\"offset\","   \
  "\"bucket\":7,\"scan\":-5,\"step\":10,\"skipped\":1,\"frame\":0,"       \
  "\"band\":1.5}"

static void test_a_window_task_posts_its_record_with_the_history_focus(void) {
  static const char ASK[] = "{\"task\":" SWEEP_WINDOW_TASK_FROM_FTW_TASKS
                            ",\"open\":[],\"wins\":[],\"rescan\":0,"
                            "\"dofs\":{\"1\":40},\"asked\":[1,2]}";
  CHECK(is_text_and_free_it(
    qx_plan_task(ASK, strlen(ASK), NULL),
    "{\"record\":{\"kind\":\"share\",\"op\":\"scan\",\"name\":\"w01.02_"
    "h0badf00d\",\"state\":\"queued\",\"srv\":\"queued\",\"frames\":[1,2],"
    "\"body\":{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"w01.02_"
    "h0badf00d\",\"window\":{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"ppi\":1730,"
    "\"bin\":2},\"focus\":{\"offset\":-5},\"frames\":[1,2]},\"keys\":\"k\","
    "\"src\":\"offset\",\"bucket\":7,\"scan\":-5,\"step\":10,\"width\":0,"
    "\"reference\":0,\"typical\":0,\"lean\":1,\"frame\":0,\"band\":1.5,"
    "\"dof\":40,\"rescan\":0,\"sharp\":[],\"more\":[]},"
    "\"say\":\"frames 1, 2 \xc2\xb7 focus -5 from history (the peek is not "
    "needed at this resolution)\",\"focus\":{\"offset\":-5,\"scale\":3460,"
    "\"source\":\"offset\"},\"full\":\"the queue is full: frames 1, 2 wait "
    "for a task to end\"}"));
}

static void test_without_history_or_offset_source_say_is_empty_focus_null(
  void) {
  static const char FRESH[] =
    "{\"task\":{\"task\":{\"name\":\"w03_h0badf00d\",\"frames\":[3]},"
    "\"name\":\"w03_h0badf00d\",\"source\":\"search\",\"skipped\":0},"
    "\"open\":[],\"wins\":[],\"rescan\":0,\"dofs\":{},\"asked\":[3]}";
  char* text = qx_plan_task(FRESH, strlen(FRESH), NULL);
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "say"), ""));
  CHECK(qx_json_get(value, "focus")->type == QX_JSON_NULL);
  qx_json_free(value);
  free(text);
}

static void test_a_task_open_already_or_done_and_not_rescanned_is_not_posted(
  void) {
  static const char OPEN[] = "{\"task\":" SWEEP_WINDOW_TASK_FROM_FTW_TASKS
                             ",\"open\":[\"w01.02_h0badf00d\"],\"wins\":[],"
                             "\"rescan\":1,\"dofs\":{},\"asked\":[1]}";
  CHECK(is_text_and_free_it(qx_plan_task(OPEN, strlen(OPEN), NULL), "null"));
  static const char DONE[] = "{\"task\":" SWEEP_WINDOW_TASK_FROM_FTW_TASKS
                             ",\"open\":[],\"wins\":[\"w01.02_h0badf00d\"],"
                             "\"rescan\":0,\"dofs\":{},\"asked\":[1]}";
  CHECK(is_text_and_free_it(qx_plan_task(DONE, strlen(DONE), NULL), "null"));
}

static void test_a_rescan_of_a_done_window_takes_the_first_free_g_k(void) {
  static const char AGAIN[] =
    "{\"task\":" SWEEP_WINDOW_TASK_FROM_FTW_TASKS
    ",\"open\":[],\"wins\":[\"w01.02_h0badf00d\","
    "\"w01.02_h0badf00d_g1\"],\"rescan\":1,\"dofs\":{},\"asked\":[1]}";
  char* again = qx_plan_task(AGAIN, strlen(AGAIN), NULL);
  qx_json* value = qx_json_parse(again, strlen(again), NULL);
  const qx_json* record = qx_json_get(value, "record");
  CHECK(qx_json_string_is(qx_json_get(record, "name"), "w01.02_h0badf00d_g2"));
  CHECK(qx_json_string_is(qx_json_get(qx_json_get(record, "body"), "name"),
                          "w01.02_h0badf00d_g2"));
  CHECK(qx_json_get(record, "dof")->number == 0);
  CHECK(qx_json_string_is(qx_json_get(value, "full"),
                          "the queue is full: frame 1 wait for a task to "
                          "end"));
  qx_json_free(value);
  free(again);
}

static bool is_posted_under(const char* name) {
  char input[256];
  ft_text_buffer buffer = {input, sizeof input, 0};
  ft_append_format(&buffer,
                   "{\"task\":{\"name\":\"%s\",\"task\":{\"frames\":[1]}},"
                   "\"open\":[],\"wins\":[]}",
                   name);
  ft_err error;
  char* text = qx_plan_task(input, strlen(input), &error);
  free(text);
  return text != NULL;
}

static void test_a_task_name_is_w_nn_dot_nn_h_8_hex_and_an_optional_g_k(void) {
  CHECK(is_posted_under("w01_h0badf00d"));
  CHECK(is_posted_under("w01.02.03_h0badf00d"));
  CHECK(is_posted_under("w01_h0badf00d_g12"));
  CHECK(is_posted_under("w1_h0badf00d") == false);
  CHECK(is_posted_under("x01_h0badf00d") == false);
  CHECK(is_posted_under("w01-02_h0badf00d") == false);
  CHECK(is_posted_under("w01_h0badf00") == false);
  CHECK(is_posted_under("w01_h0BADF00D") == false);
  CHECK(is_posted_under("w01_h0badf00dx") == false);
  CHECK(is_posted_under("w01_h0badf00d_g") == false);
}

static void test_band_margin_is_12_over_bin_lines_plus_1_each_side(void) {
  const double at_1730_ppi_bin_2_crop_1000_um_in[8] = {1730, 2,    0,    0,
                                                       1000, 2000, 3000, 4000};
  CHECK(
    is_text_and_free_it(qx_plan_band(at_1730_ppi_bin_2_crop_1000_um_in, NULL),
                        "{\"y0\":129,\"ny\":287,\"x0\":68,\"nx\":204}"));
}

static void test_band_refuses_numbers_that_are_not_finite(void) {
  const double bin_0[8] = {1730, 0, 0, 0, 0, 0, 1, 1};
  ft_err error;
  CHECK(qx_plan_band(bin_0, &error) == NULL);
}

static void test_sharp_reads_a_null_score_as_nan(void) {
  static const char SHARP[] = "[[-10,0.1],[0,null],[10,0.3]]";
  qx_plan_sharp sharp;
  CHECK(qx_plan_sharp_read(SHARP, strlen(SHARP), &sharp, NULL) == 0);
  CHECK(sharp.count == 3 && sharp.best == 0.3 && isnan(sharp.scores[1]));
  qx_plan_sharp_free(&sharp);
}

static void test_a_null_score_counts_as_0_for_the_best(void) {
  static const char SHARP[] = "[[0,null],[1,-0.5]]";
  qx_plan_sharp sharp;
  CHECK(qx_plan_sharp_read(SHARP, strlen(SHARP), &sharp, NULL) == 0);
  CHECK(sharp.best == 0);
  qx_plan_sharp_free(&sharp);
}

static void test_no_crop_has_a_best_of_minus_infinity(void) {
  qx_plan_sharp sharp;
  CHECK(qx_plan_sharp_read("[]", 2, &sharp, NULL) == 0);
  CHECK(sharp.count == 0 && sharp.best == -INFINITY);
  qx_plan_sharp_free(&sharp);
}

static void test_sharp_refuses_a_non_array_or_a_crop_that_is_no_pair(void) {
  qx_plan_sharp sharp;
  ft_err error;
  CHECK(qx_plan_sharp_read("{}", 2, &sharp, &error) == -1);
  CHECK(qx_plan_sharp_read("[1]", 3, &sharp, &error) == -1);
}

static void test_found_offset_is_the_peak_rounded_or_nan_without_one(void) {
  CHECK(qx_plan_found_offset("{\"peak\":-2.5}", 13) == -2);
  CHECK(isnan(qx_plan_found_offset("{}", 2)));
  CHECK(isnan(qx_plan_found_offset(NULL, 0)));
}

static const char FOUND[] =
  "{\"peak\":4.5,\"top\":0.25,\"width\":1.1,\"crops\":3}";
static const char IN_FOCUS_CHECK[] =
  "{\"peak\":5,\"top\":0.4,\"width\":0.9,\"off\":0,\"dof\":41,\"soft\":0}";
static const char KEPT_AS_FOUND[] =
  "{\"say\":\"\",\"peak\":4.5,\"top\":0.25,\"width\":1.1000000000000001,"
  "\"crops\":3}";

static char* after(const char* check, double band_score) {
  return qx_plan_after(check, strlen(check), band_score, 0.25, FOUND,
                       strlen(FOUND), "frame 3", NULL);
}

static void test_a_soft_trusted_check_says_rescan_and_takes_its_fit(void) {
  static const char SOFT[] =
    "{\"peak\":30,\"top\":0.4,\"width\":0,\"off\":25,\"dof\":41,\"soft\":1}";
  CHECK(is_text_and_free_it(
    after(SOFT, 0.3),
    "{\"say\":\"frame 3: its focus was off by 25 steps (more "
    "than DOF95/2 = 21): soft, rescan it\",\"peak\":30,"
    "\"top\":0.40000000000000002,\"width\":1.1000000000000001,"
    "\"crops\":3}"));
}

static void test_an_in_focus_check_takes_the_bands_own_score(void) {
  CHECK(is_text_and_free_it(after(IN_FOCUS_CHECK, 0.3),
                            "{\"say\":\"\",\"peak\":5,\"top\":0."
                            "29999999999999999,"
                            "\"width\":0.90000000000000002,\"crops\":3}"));
}

static void test_a_band_over_twice_or_under_half_the_best_crop_keeps_found(
  void) {
  CHECK(is_text_and_free_it(after(IN_FOCUS_CHECK, 0.6), KEPT_AS_FOUND));
  CHECK(is_text_and_free_it(after(IN_FOCUS_CHECK, 0.1), KEPT_AS_FOUND));
}

static void test_no_check_or_a_fit_over_2_dof95_off_keeps_found(void) {
  CHECK(is_text_and_free_it(after("{\"none\":1}", NAN), KEPT_AS_FOUND));
  static const char FAR_OFF[] =
    "{\"peak\":5,\"top\":0.4,\"width\":0.9,\"off\":83,\"dof\":41,\"soft\":0}";
  CHECK(is_text_and_free_it(after(FAR_OFF, 0.3), KEPT_AS_FOUND));
}

static void test_an_answer_on_a_peak_adds_offset_half_dof_focus_and_say(void) {
  static const char PEAK[] =
    "{\"peak\":-0.4,\"top\":0.5,\"width\":1,\"crops\":1,\"step\":5,"
    "\"stats\":\"s\"}";
  CHECK(is_text_and_free_it(
    qx_plan_answer(PEAK, strlen(PEAK), 0, 1730, 2, "frame 1", NULL),
    "{\"peak\":-0.40000000000000002,\"top\":0.5,\"width\":1,"
    "\"crops\":1,\"step\":5,\"stats\":\"s\",\"offset\":-0,"
    "\"half\":0,\"focus\":{\"offset\":-0,\"scale\":3460,"
    "\"source\":\"search\"},\"say\":\"frame 1 \xc2\xb7 focus 0 "
    "(1 crop)\"}"));
}

static void test_an_answer_says_dof_plus_minus_half_when_known(void) {
  static const char MORE[] = "{\"peak\":12.5,\"crops\":4}";
  char* more =
    qx_plan_answer(MORE, strlen(MORE), 41, 1730, 1, "frames 1, 2", NULL);
  CHECK(strstr(more,
               "\"say\":\"frames 1, 2 \xc2\xb7 focus +13 (4 crops) "
               "\xc2\xb7 DOF \xc2\xb1"
               "21 steps\"") != NULL);
  free(more);
}

static void test_an_answer_without_a_peak_says_not_scanned(void) {
  static const char NONE[] = "{\"none\":\"flat\",\"edge\":0}";
  CHECK(is_text_and_free_it(
    qx_plan_answer(NONE, strlen(NONE), 41, 1730, 1, "frame 1", NULL),
    "{\"none\":\"flat\",\"edge\":0,\"say\":\"frame 1: no focus "
    "peak (flat): not scanned; Confirm sends them again\"}"));
}

static void test_an_answer_with_a_next_crop_is_as_it_is(void) {
  static const char NEXT[] = "{\"next\":20,\"step\":5}";
  CHECK(is_text_and_free_it(
    qx_plan_answer(NEXT, strlen(NEXT), 41, 1730, 1, "frame 1", NULL), NEXT));
}

static void test_frame_names_are_nn_zero_padded_then_nn_2_up_to_nn_999(void) {
  char* names = qx_plan_frame_names(7);
  CHECK(strncmp(names, "{\"names\":[\"07\",\"07_2\",\"07_3\",", 29) == 0);
  CHECK(strstr(names,
               "\"07_999\"],\"full\":\"library: too many 07 "
               "files\"}") != NULL);
  CHECK(strstr(names, "07_1000") == NULL);
  free(names);
  names = qx_plan_frame_names(12);
  CHECK(strncmp(names, "{\"names\":[\"12\",\"12_2\"", 20) == 0);
  free(names);
}

static void test_split_cut_is_the_hover_line_else_the_last_tap_else_middle(
  void) {
  CHECK(qx_plan_split_cut(10, 20, 15, NAN, NAN, 1) == 15);
  CHECK(qx_plan_split_cut(10, 20, 0, 1, 12, 1) == 12);
  CHECK(qx_plan_split_cut(10, 20, 30, 2, 12, 1) == 20);
  CHECK(qx_plan_split_cut(10, 20, 10, 1, 30, 1) == 20);
}

int main(void) {
  test_round_is_js_math_round_halves_up_and_keeps_minus_zero();
  test_to_int32_is_js_toint32_truncating_wrapping_nan_to_0();
  test_a_planned_frame_takes_the_px_of_its_ppi_else_the_scans();
  test_a_frames_peek_is_its_own_else_peek_on();
  test_a_frame_is_fastest_only_when_its_own_says_so();
  test_a_frame_wants_hdr_only_when_its_own_says_so();
  test_sizes_follow_the_jobs_frame_numbers_in_any_order();
  test_some_asked_and_no_px_above_0_is_nothing_to_plan();
  test_dofs_list_each_frame_in_a_window_group_not_0();
  test_a_window_task_posts_its_record_with_the_history_focus();
  test_without_history_or_offset_source_say_is_empty_focus_null();
  test_a_task_open_already_or_done_and_not_rescanned_is_not_posted();
  test_a_rescan_of_a_done_window_takes_the_first_free_g_k();
  test_a_task_name_is_w_nn_dot_nn_h_8_hex_and_an_optional_g_k();
  test_band_margin_is_12_over_bin_lines_plus_1_each_side();
  test_band_refuses_numbers_that_are_not_finite();
  test_sharp_reads_a_null_score_as_nan();
  test_a_null_score_counts_as_0_for_the_best();
  test_no_crop_has_a_best_of_minus_infinity();
  test_sharp_refuses_a_non_array_or_a_crop_that_is_no_pair();
  test_found_offset_is_the_peak_rounded_or_nan_without_one();
  test_a_soft_trusted_check_says_rescan_and_takes_its_fit();
  test_an_in_focus_check_takes_the_bands_own_score();
  test_a_band_over_twice_or_under_half_the_best_crop_keeps_found();
  test_no_check_or_a_fit_over_2_dof95_off_keeps_found();
  test_an_answer_on_a_peak_adds_offset_half_dof_focus_and_say();
  test_an_answer_says_dof_plus_minus_half_when_known();
  test_an_answer_without_a_peak_says_not_scanned();
  test_an_answer_with_a_next_crop_is_as_it_is();
  test_frame_names_are_nn_zero_padded_then_nn_2_up_to_nn_999();
  test_split_cut_is_the_hover_line_else_the_last_tap_else_middle();
  return TEST_DONE();
}
