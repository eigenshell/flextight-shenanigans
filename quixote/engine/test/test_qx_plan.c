/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_focus_probe.h"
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
  "\"px\":[[1730,2450],[3200,4500]],\"focus_probe\":{\"2\":1,\"3\":null},"
  "\"focus_probe_on\":0,\"fastest\":{\"3\":1,\"2\":0}}";

static void test_a_planned_frame_takes_the_px_of_its_ppi_else_the_scans(void) {
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES, 3,
                           &sizes, NULL) == 0);
  CHECK(sizes.count == 3 && sizes.is_empty == false);
  CHECK(sizes.target_long_side_px_or_0_unplanned[0] == 2450 &&
        sizes.target_long_side_px_or_0_unplanned[1] == 0 &&
        sizes.target_long_side_px_or_0_unplanned[2] == 4500);
  qx_plan_sizes_free(&sizes);
}

static void test_a_frames_focus_probe_is_its_own_else_focus_probe_on(void) {
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES, 3,
                           &sizes, NULL) == 0);
  CHECK(sizes.focus_probe_before_window[0] == 0 &&
        sizes.focus_probe_before_window[1] == 1 &&
        sizes.focus_probe_before_window[2] == 0);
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

static void test_a_1220_ppi_frame_is_fastest_whatever_its_switch_says(void) {
  static const char SPEC[] =
    "{\"planned\":[1,2,3],\"some\":1,\"ppi\":{\"2\":1220},"
    "\"scan_ppi\":1730,\"px\":[[1730,2450],[1220,1729]],"
    "\"fastest\":{\"1\":0,\"2\":0,\"3\":1}}";
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SPEC, strlen(SPEC), JOB_FRAMES, 3, &sizes, NULL) ==
        0);
  CHECK(sizes.speed_over_dmax[0] == 0 &&
        sizes.speed_over_dmax[1] == 1 &&
        sizes.speed_over_dmax[2] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_sizes_follow_the_jobs_frame_numbers_in_any_order(void) {
  static const int32_t JOB_FRAMES_SHUFFLED[] = {3, 1, 2};
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SIZES_SPEC, strlen(SIZES_SPEC), JOB_FRAMES_SHUFFLED,
                           3, &sizes, NULL) == 0);
  CHECK(sizes.count == 3);
  CHECK(sizes.target_long_side_px_or_0_unplanned[0] == 4500 &&
        sizes.target_long_side_px_or_0_unplanned[1] == 2450 &&
        sizes.target_long_side_px_or_0_unplanned[2] == 0);
  CHECK(sizes.focus_probe_before_window[0] == 0 &&
        sizes.focus_probe_before_window[1] == 0 &&
        sizes.focus_probe_before_window[2] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_a_skipped_frame_is_never_planned(void) {
  static const char SKIPPED[] =
    "{\"planned\":[1,2],\"some\":1,\"decision\":{\"1\":\"skipped\","
    "\"2\":\"confirmed\"},\"scan_ppi\":1730,\"px\":[[1730,2450]]}";
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SKIPPED, strlen(SKIPPED), JOB_FRAMES, 2, &sizes,
                           NULL) == 0);
  CHECK(sizes.target_long_side_px_or_0_unplanned[0] == 0 &&
        sizes.target_long_side_px_or_0_unplanned[1] == 2450);
  qx_plan_sizes_free(&sizes);
}

static void test_some_asked_and_no_px_above_0_is_nothing_to_plan(void) {
  static const char NO_PX_FOR_THE_PPI[] =
    "{\"planned\":[1],\"some\":1,\"ppi\":{},"
    "\"scan_ppi\":999,\"px\":[[1730,2450]],\"focus_probe\":{},"
    "\"focus_probe_on\":1}";
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(NO_PX_FOR_THE_PPI, strlen(NO_PX_FOR_THE_PPI),
                           JOB_FRAMES, 1, &sizes, NULL) == 0);
  CHECK(sizes.is_empty &&
        sizes.target_long_side_px_or_0_unplanned[0] == 0 &&
        sizes.focus_probe_before_window[0] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_dofs_list_each_frame_in_a_scan_not_0(void) {
  static const char JOB[] =
    "{\"frames\":[{\"n\":1,\"scan\":1,\"dof\":37},"
    "{\"n\":2,\"scan\":0,\"dof\":12},{\"n\":12,\"scan\":2,\"dof\":0}]}";
  CHECK(is_text_and_free_it(qx_plan_dofs(JOB, strlen(JOB), NULL),
                            "{\"1\":37,\"12\":0}"));
}

static void test_dofs_refuse_a_frame_whose_n_writes_no_key(void) {
  static const char JOB[] = "{\"frames\":[{\"n\":[],\"scan\":1,\"dof\":37}]}";
  ft_err error;
  CHECK(qx_plan_dofs(JOB, strlen(JOB), &error) == NULL);
  CHECK(strcmp(error.message, "dofs: a scanned frame's n writes no key") == 0);
}

#define OFFSET_WINDOW_TASK_FROM_FTW_TASKS                                 \
  "{\"task\":{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"w01.02_"       \
  "h0badf00d\",\"window\":{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"ppi\":1730," \
  "\"bin\":2},\"focus\":{\"offset\":-5},\"frames\":[1,2]},"               \
  "\"name\":\"w01.02_h0badf00d\",\"keys\":\"k\",\"source\":\"offset\","   \
  "\"bucket\":7,\"scan\":-5,\"step\":10,\"skipped\":1,\"ccd\":900,"       \
  "\"lens\":2000,\"frame\":0,\"band\":1.5}"

static void test_a_window_task_posts_its_record_with_the_history_focus(void) {
  static const char ASK[] = "{\"task\":" OFFSET_WINDOW_TASK_FROM_FTW_TASKS
                            ",\"open\":[],\"wins\":[],\"rescan\":0,"
                            "\"dofs\":{\"1\":40},\"asked\":[1,2]}";
  CHECK(is_text_and_free_it(
    qx_plan_task(ASK, strlen(ASK), NULL),
    "{\"record\":{\"kind\":\"scan\",\"op\":\"scan\",\"name\":\"w01.02_"
    "h0badf00d\",\"window\":true,\"state\":\"queued\",\"srv\":\"queued\","
    "\"frames\":[1,2],"
    "\"body\":{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"w01.02_"
    "h0badf00d\",\"window\":{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"ppi\":1730,"
    "\"bin\":2},\"focus\":{\"offset\":-5},\"frames\":[1,2]},\"keys\":\"k\","
    "\"src\":\"offset\",\"bucket\":7,\"scan\":-5,\"step\":10,\"width\":0,"
    "\"reference\":0,\"lean\":1,\"frame\":0,\"band\":1.5,"
    "\"dof\":40,\"rescan\":0,\"sharp\":[],\"more\":[]},"
    "\"say\":\"frames 1, 2: using focus map.\",\"focus\":{\"offset\":-5,"
    "\"scale\":3460,\"source\":\"offset\",\"ccd\":900,\"lens\":2000,"
    "\"expected\":-5,\"peak\":null,\"top\":null,\"crops\":[],"
    "\"check\":null},\"full\":\"frames 1, 2 wait for the scanner to "
    "finish\"}"));
}

static void test_without_history_or_offset_source_say_is_empty_focus_null(
  void) {
  static const char FRESH[] =
    "{\"task\":{\"task\":{\"name\":\"w03_h0badf00d\",\"frames\":[3]},"
    "\"name\":\"w03_h0badf00d\",\"source\":\"probe\",\"skipped\":0},"
    "\"open\":[],\"wins\":[],\"rescan\":0,\"dofs\":{},\"asked\":[3]}";
  char* text = qx_plan_task(FRESH, strlen(FRESH), NULL);
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "say"), ""));
  CHECK(qx_json_get(value, "focus")->type == QX_JSON_NULL);
  qx_json_free(value);
  free(text);
}

static void test_the_record_names_the_frames_the_focus_started_from(void) {
  static const char ASK[] =
    "{\"task\":{\"task\":{\"name\":\"w03_h0badf00d\",\"frames\":[3]},"
    "\"name\":\"w03_h0badf00d\",\"source\":\"probe\",\"skipped\":0,"
    "\"offset_from\":{\"frame\":2,\"offset\":30},"
    "\"lean_from\":{\"frame\":1,\"offset\":10}},"
    "\"open\":[],\"wins\":[],\"rescan\":0,\"dofs\":{},\"asked\":[3]}";
  char* text = qx_plan_task(ASK, strlen(ASK), NULL);
  CHECK(strstr(text, "\"offset_from\":{\"frame\":2,\"offset\":30}") != NULL);
  CHECK(strstr(text, "\"lean_from\":{\"frame\":1,\"offset\":10}") != NULL);
  free(text);
}

static void test_a_task_open_already_or_done_and_not_rescanned_is_not_posted(
  void) {
  static const char OPEN[] = "{\"task\":" OFFSET_WINDOW_TASK_FROM_FTW_TASKS
                             ",\"open\":[\"w01.02_h0badf00d\"],\"wins\":[],"
                             "\"rescan\":1,\"dofs\":{},\"asked\":[1]}";
  CHECK(is_text_and_free_it(qx_plan_task(OPEN, strlen(OPEN), NULL), "null"));
  static const char DONE[] = "{\"task\":" OFFSET_WINDOW_TASK_FROM_FTW_TASKS
                             ",\"open\":[],\"wins\":[\"w01.02_h0badf00d\"],"
                             "\"rescan\":0,\"dofs\":{},\"asked\":[1]}";
  CHECK(is_text_and_free_it(qx_plan_task(DONE, strlen(DONE), NULL), "null"));
}

static void test_a_rescan_of_a_done_window_takes_the_first_free_g_k(void) {
  static const char AGAIN[] =
    "{\"task\":" OFFSET_WINDOW_TASK_FROM_FTW_TASKS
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
                          "frame 1 waits for the scanner to finish"));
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
  CHECK(sharp.count == 3 && isnan(sharp.scores[1]) && sharp.offsets[2] == 10);
  qx_plan_sharp_free(&sharp);
}

static void test_sharp_refuses_a_non_array_or_a_crop_that_is_no_pair(void) {
  qx_plan_sharp sharp;
  ft_err error;
  CHECK(qx_plan_sharp_read("{}", 2, &sharp, &error) == -1);
  CHECK(qx_plan_sharp_read("[1]", 3, &sharp, &error) == -1);
}

static double check_of(double band_score, const char* found) {
  char* text = qx_plan_probe_check(band_score, found, strlen(found), NULL);
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  const qx_json* check = qx_json_get(value, "check");
  double ratio = check->type == QX_JSON_NUMBER ? check->number : NAN;
  qx_json_free(value);
  free(text);
  return ratio;
}

static void test_frame_4_of_2026_12_08_checks_at_96_5_percent(void) {
  static const char FRAME_4_FOUND[] =
    "{\"peak\":-1077,\"top\":0.1201,\"width\":1,\"k\":1e-7,"
    "\"crops\":3}";
  CHECK_NEAR(check_of(0.1159, FRAME_4_FOUND), 0.965, 0.001);
}

static void test_the_check_is_taken_at_the_offset_scanned_on_the_curve(void) {
  static const char HALF_STEP_OFF[] =
    "{\"peak\":10.5,\"top\":0.5,\"k\":0.01,\"crops\":3}";
  CHECK_NEAR(check_of(0.5 * exp(-0.01 * 0.25), HALF_STEP_OFF), 1, 1e-12);
}

static void test_no_band_score_or_no_curve_is_no_check(void) {
  static const char FOUND[] = "{\"peak\":0,\"top\":0.5,\"k\":0.01}";
  CHECK(isnan(check_of(NAN, FOUND)));
  CHECK(isnan(check_of(0, FOUND)));
  CHECK(isnan(check_of(0.4, "{\"peak\":0}")));
}

static qx_plan_probe_asked asked_at(double dof, double ppi, double bin,
                                    double centre) {
  qx_plan_probe_asked asked = {dof, ppi, bin, centre, &ft_lens_default};
  return asked;
}

static void test_an_answer_on_a_peak_adds_offset_half_dof_focus_and_say(void) {
  static const char PEAK[] =
    "{\"peak\":-0.4,\"top\":0.5,\"width\":1,\"k\":0.001,\"crops\":3,"
    "\"step\":5}";
  qx_plan_probe_asked asked = asked_at(0, 1730, 2, -900);
  int64_t ccd, lens;
  CHECK(ft_find_focused_optics_positions(&ft_lens_default, 3460, 0, &ccd,
                                         &lens) == 0);
  char* text = qx_plan_answer(PEAK, strlen(PEAK), &asked, "frame 1", NULL);
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  const qx_json* focus = qx_json_get(value, "focus");
  CHECK(qx_json_string_is(qx_json_get(value, "say"), "frame 1: focus found."));
  CHECK(qx_json_get(value, "offset")->number == 0);
  CHECK(qx_json_string_is(qx_json_get(focus, "source"), "probe"));
  CHECK(qx_json_get(focus, "scale")->number == 3460);
  CHECK(qx_json_get(focus, "ccd")->number == (double)ccd);
  CHECK(qx_json_get(focus, "lens")->number == (double)lens);
  CHECK(qx_json_get(focus, "expected")->number == -900);
  CHECK_NEAR(qx_json_get(focus, "peak")->number, -0.4, 1e-12);
  CHECK(qx_json_get(focus, "top")->number == 0.5);
  CHECK(qx_json_get(focus, "check")->type == QX_JSON_NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "act"), "focus"));
  CHECK(qx_json_get(value, "calibration")->number == 0);
  qx_json_free(value);
  free(text);
}

static void test_no_focus_say_tells_steps_dof_or_scores(void) {
  static const char MORE[] = "{\"peak\":12.5,\"top\":0.07,\"crops\":4}";
  qx_plan_probe_asked asked = asked_at(41, 1730, 1, 0);
  char* more = qx_plan_answer(MORE, strlen(MORE), &asked, "frames 1, 2", NULL);
  qx_json* value = qx_json_parse(more, strlen(more), NULL);
  const qx_json* say = qx_json_get(value, "say");
  CHECK(qx_json_string_is(say, "frames 1, 2: focus found."));
  qx_json_free(value);
  free(more);
}

static void test_an_answer_without_a_peak_says_why_and_not_scanned(void) {
  char none[160];
  snprintf(none, sizeof none, "{\"none\":\"%s\",\"edge\":0}",
           ft_describe_probe_why(FT_PROBE_WHY_FLAT));
  qx_plan_probe_asked asked = asked_at(41, 1730, 1, 0);
  char* text = qx_plan_answer(none, strlen(none), &asked, "frame 1", NULL);
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "say"),
                          "frame 1: unable to determine focus, no suitable "
                          "texture found. Not scanned; Confirm sends them "
                          "again."));
  CHECK(qx_json_string_is(qx_json_get(value, "act"), "drop"));
  CHECK(qx_json_get(value, "calibration")->type == QX_JSON_NULL);
  qx_json_free(value);
  free(text);
  snprintf(none, sizeof none, "{\"none\":\"%s\",\"edge\":1}",
           ft_describe_probe_why(FT_PROBE_WHY_FLAT));
  text = qx_plan_answer(none, strlen(none), &asked, "frame 1", NULL);
  value = qx_json_parse(text, strlen(text), NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "act"), "drop"));
  CHECK(qx_json_get(value, "calibration")->number == 1);
  qx_json_free(value);
  free(text);
}

static void test_an_answer_with_a_next_crop_puts_a_sweep_of_it(void) {
  static const char NEXT[] = "{\"next\":20,\"step\":5}";
  qx_plan_probe_asked asked = asked_at(41, 1730, 1, 0);
  CHECK(is_text_and_free_it(
    qx_plan_answer(NEXT, strlen(NEXT), &asked, "frame 1", NULL),
    "{\"next\":20,\"step\":5,\"focus_body\":{\"sweep\":[20]},"
    "\"act\":\"sweep\",\"calibration\":null}"));
}

static void test_an_answer_on_a_peak_puts_its_offset_and_keeps_found(void) {
  static const char PEAK[] =
    "{\"peak\":12.6,\"top\":0.5,\"width\":1,\"k\":0.001,\"crops\":3}";
  qx_plan_probe_asked asked = asked_at(0, 1730, 2, 0);
  char* text = qx_plan_answer(PEAK, strlen(PEAK), &asked, "frame 1", NULL);
  CHECK(strstr(text,
               ",\"focus_body\":{\"offset\":13},\"found\":{"
               "\"peak\":12.6,\"top\":0.5,\"width\":1,\"crops\":3,"
               "\"k\":0.001}") != NULL);
  free(text);
}

static void test_an_answer_without_a_peak_puts_nothing(void) {
  static const char NONE[] = "{\"none\":\"flat\",\"edge\":0}";
  qx_plan_probe_asked asked = asked_at(41, 1730, 1, 0);
  char* text = qx_plan_answer(NONE, strlen(NONE), &asked, "frame 1", NULL);
  CHECK(strstr(text, "focus_body") == NULL && strstr(text, "found") == NULL);
  free(text);
}

static void test_a_single_pass_without_a_peak_keeps_the_last_focus(void) {
  static const char NONE[] = "{\"none\":\"flat.\",\"edge\":1}";
  qx_plan_probe_asked asked = asked_at(41, 1730, 1, -900);
  char* text =
    qx_plan_single_pass_answer(NONE, strlen(NONE), &asked, "frame 1", NULL);
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  CHECK(qx_json_string_is(qx_json_get(value, "act"), "focus"));
  CHECK(qx_json_get(qx_json_get(value, "focus_body"), "offset")->number ==
        -900);
  CHECK(qx_json_get(value, "found")->type == QX_JSON_NULL);
  CHECK(qx_json_get(value, "calibration")->number == 1);
  CHECK(qx_json_string_is(qx_json_get(value, "say"),
                          "frame 1: flat. Scanned at the last known focus."));
  qx_json_free(value);
  free(text);
  static const char PEAK[] = "{\"peak\":12.6,\"top\":0.5,\"crops\":3}";
  char* same = qx_plan_answer(PEAK, strlen(PEAK), &asked, "frame 1", NULL);
  CHECK(is_text_and_free_it(
    qx_plan_single_pass_answer(PEAK, strlen(PEAK), &asked, "frame 1", NULL),
    same));
  free(same);
}

static int step_gives_exactly(const char* input, const char* want) {
  ft_err error;
  char* got = qx_plan_probe_step(input, strlen(input), &error);
  if(got == NULL) fprintf(stderr, "step refused: %s\n", error.message);
  return got != NULL && is_text_and_free_it(got, want);
}

static int step_is_refused_with(const char* input, const char* why) {
  ft_err error;
  char* got = qx_plan_probe_step(input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(refused == 0) fprintf(stderr, "step gave %s\n", got ? got : "-");
  free(got);
  return refused;
}

static void test_a_step_measures_each_crop_arrived_at_its_sweep_offset(void) {
  CHECK(step_gives_exactly(
    "{\"sweep\":[-10,10],\"more\":[30],\"crops\":3,\"measured\":1}",
    "{\"measure\":[[2,10],[3,30]]}"));
  CHECK(step_gives_exactly("{\"sweep\":[-10,10],\"crops\":1,\"measured\":0}",
                           "{\"measure\":[[1,-10]]}"));
}

static void test_a_step_waits_until_a_crop_arrives_past_those_measured(void) {
  CHECK(step_gives_exactly(
    "{\"sweep\":[-10,10],\"more\":[],\"crops\":2,\"measured\":2}",
    "{\"measure\":[]}"));
  CHECK(step_gives_exactly("{\"sweep\":[-10,10],\"more\":[],\"measured\":0}",
                           "{\"measure\":[]}"));
}

static void test_a_step_refuses_a_probe_sent_from_another_page(void) {
  CHECK(step_is_refused_with("{\"sweep\":null,\"crops\":2,\"measured\":0}",
                             "its focus probe waits for an answer this page "
                             "cannot give (the probe was sent from another "
                             "page)"));
}

static void test_a_step_refuses_a_crop_past_every_offset_asked(void) {
  CHECK(step_is_refused_with(
    "{\"sweep\":[-10],\"more\":[],\"crops\":2,\"measured\":0}",
    "focus probe: crop 2 has no offset"));
}

static void test_frame_names_are_nn_zero_padded_then_nn_2_up_to_nn_999(void) {
  char* names = qx_plan_frame_names("", 7);
  CHECK(strncmp(names, "{\"names\":[\"07\",\"07_2\",\"07_3\",", 29) == 0);
  CHECK(strstr(names,
               "\"07_999\"],\"full\":\"library: too many 07 "
               "files\"}") != NULL);
  CHECK(strstr(names, "07_1000") == NULL);
  free(names);
  names = qx_plan_frame_names("", 12);
  CHECK(strncmp(names, "{\"names\":[\"12\",\"12_2\"", 20) == 0);
  free(names);
  names = qx_plan_frame_names("2_", 13);
  CHECK(strncmp(names, "{\"names\":[\"2_13\",\"2_13_2\",\"2_13_3\",", 34) == 0);
  CHECK(
    strstr(names, "\"2_13_999\"],\"full\":\"library: too many 2_13 files\"}") !=
    NULL);
  free(names);
  names = qx_plan_frame_names("1_", 7);
  CHECK(strncmp(names, "{\"names\":[\"1_07\",\"1_07_2\"", 24) == 0);
  free(names);
  names = qx_plan_frame_names("", 7);
  CHECK(strncmp(names, "{\"names\":[\"07\",\"07_2\"", 20) == 0);
  free(names);
  names = qx_plan_frame_names("a\"b", 7);
  CHECK(strncmp(names, "{\"names\":[\"a\\\"b07\",", 19) == 0);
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
  test_a_frames_focus_probe_is_its_own_else_focus_probe_on();
  test_a_frame_is_fastest_only_when_its_own_says_so();
  test_a_1220_ppi_frame_is_fastest_whatever_its_switch_says();
  test_sizes_follow_the_jobs_frame_numbers_in_any_order();
  test_a_skipped_frame_is_never_planned();
  test_some_asked_and_no_px_above_0_is_nothing_to_plan();
  test_dofs_list_each_frame_in_a_scan_not_0();
  test_dofs_refuse_a_frame_whose_n_writes_no_key();
  test_a_window_task_posts_its_record_with_the_history_focus();
  test_without_history_or_offset_source_say_is_empty_focus_null();
  test_the_record_names_the_frames_the_focus_started_from();
  test_a_task_open_already_or_done_and_not_rescanned_is_not_posted();
  test_a_rescan_of_a_done_window_takes_the_first_free_g_k();
  test_a_task_name_is_w_nn_dot_nn_h_8_hex_and_an_optional_g_k();
  test_band_margin_is_12_over_bin_lines_plus_1_each_side();
  test_band_refuses_numbers_that_are_not_finite();
  test_sharp_reads_a_null_score_as_nan();
  test_sharp_refuses_a_non_array_or_a_crop_that_is_no_pair();
  test_frame_4_of_2026_12_08_checks_at_96_5_percent();
  test_the_check_is_taken_at_the_offset_scanned_on_the_curve();
  test_no_band_score_or_no_curve_is_no_check();
  test_an_answer_on_a_peak_adds_offset_half_dof_focus_and_say();
  test_no_focus_say_tells_steps_dof_or_scores();
  test_an_answer_without_a_peak_says_why_and_not_scanned();
  test_an_answer_with_a_next_crop_puts_a_sweep_of_it();
  test_an_answer_on_a_peak_puts_its_offset_and_keeps_found();
  test_an_answer_without_a_peak_puts_nothing();
  test_a_single_pass_without_a_peak_keeps_the_last_focus();
  test_a_step_measures_each_crop_arrived_at_its_sweep_offset();
  test_a_step_waits_until_a_crop_arrives_past_those_measured();
  test_a_step_refuses_a_probe_sent_from_another_page();
  test_a_step_refuses_a_crop_past_every_offset_asked();
  test_frame_names_are_nn_zero_padded_then_nn_2_up_to_nn_999();
  test_split_cut_is_the_hover_line_else_the_last_tap_else_middle();
  return TEST_DONE();
}
