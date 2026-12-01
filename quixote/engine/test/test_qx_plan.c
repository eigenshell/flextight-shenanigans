/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_plan: the review's planning of its windows, as review.js planned
 * them (its postPlan, putJob, afterFollow, answer, frameBase and
 * splitFrame). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_plan.h"
#include "test/ftest.h"

/* text (freed) is want, else said */
static int is_text(char* text, const char* want) {
  int same = text != NULL && strcmp(text, want) == 0;
  if(same == 0) fprintf(stderr, "said %s\nwant %s\n", text, want);
  free(text);
  return same;
}

static void test_js_numbers(void) {
  CHECK(qx_plan_round(2.5) == 3);
  CHECK(qx_plan_round(-2.5) == -2);
  CHECK(qx_plan_round(-0.4) == 0 && signbit(qx_plan_round(-0.4)));
  CHECK(qx_plan_round(0.49999999999999994) == 0);
  CHECK(qx_plan_to_int32(3.9) == 3);
  CHECK(qx_plan_to_int32(-3.9) == -3);
  CHECK(qx_plan_to_int32(NAN) == 0);
  CHECK(qx_plan_to_int32(4294967297.0) == 1);
}

static void test_sizes(void) {
  static const char SPEC[] =
    "{\"frames\":[1,2,3],\"planned\":[1,3],\"some\":1,"
    "\"ppi\":{\"3\":3200},\"scan_ppi\":1730,"
    "\"px\":[[1730,2450],[3200,4500]],\"peek\":{\"2\":1,\"3\":null},"
    "\"peek_on\":0}";
  qx_plan_sizes sizes;
  CHECK(qx_plan_sizes_read(SPEC, strlen(SPEC), &sizes, NULL) == 0);
  CHECK(sizes.count == 3 && sizes.is_empty == false);
  CHECK(sizes.px[0] == 2450 && sizes.px[1] == 0 && sizes.px[2] == 4500);
  CHECK(sizes.peeks[0] == 0 && sizes.peeks[1] == 1 && sizes.peeks[2] == 0);
  qx_plan_sizes_free(&sizes);
  /* nothing planned (or no px for the ppi): nothing to plan, some asked */
  static const char NONE[] =
    "{\"frames\":[1],\"planned\":[1],\"some\":1,\"ppi\":{},"
    "\"scan_ppi\":999,\"px\":[[1730,2450]],\"peek\":{},\"peek_on\":1}";
  CHECK(qx_plan_sizes_read(NONE, strlen(NONE), &sizes, NULL) == 0);
  CHECK(sizes.is_empty && sizes.px[0] == 0 && sizes.peeks[0] == 1);
  qx_plan_sizes_free(&sizes);
}

static void test_dofs(void) {
  static const char JOB[] =
    "{\"frames\":[{\"n\":1,\"group\":1,\"dof\":37},"
    "{\"n\":2,\"group\":0,\"dof\":12},{\"n\":12,\"group\":2,\"dof\":0}]}";
  CHECK(is_text(qx_plan_dofs(JOB, strlen(JOB), NULL), "{\"1\":37,\"12\":0}"));
}

/* a sweep window's task as ftw_tasks gives it */
#define TASK                                                              \
  "{\"task\":{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"w01.02_"      \
  "h0badf00d\",\"window\":{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"ppi\":1730," \
  "\"bin\":2},\"focus\":{\"offset\":-5},\"frames\":[1,2]},"               \
  "\"name\":\"w01.02_h0badf00d\",\"keys\":\"k\",\"source\":\"offset\","   \
  "\"bucket\":7,\"scan\":-5,\"step\":10,\"skipped\":1,\"frame\":0,"       \
  "\"band\":1.5}"

static void test_task(void) {
  static const char ASK[] = "{\"task\":" TASK
                            ",\"open\":[],\"wins\":[],\"rescan\":0,"
                            "\"dofs\":{\"1\":40},\"asked\":[1,2]}";
  CHECK(is_text(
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
  /* open already; done and not a rescan */
  static const char OPEN[] = "{\"task\":" TASK
                             ",\"open\":[\"w01.02_h0badf00d\"],\"wins\":[],"
                             "\"rescan\":1,\"dofs\":{},\"asked\":[1]}";
  CHECK(is_text(qx_plan_task(OPEN, strlen(OPEN), NULL), "null"));
  static const char DONE[] = "{\"task\":" TASK
                             ",\"open\":[],\"wins\":[\"w01.02_h0badf00d\"],"
                             "\"rescan\":0,\"dofs\":{},\"asked\":[1]}";
  CHECK(is_text(qx_plan_task(DONE, strlen(DONE), NULL), "null"));
  /* a rescan of a window done: the first _g<k> free */
  static const char AGAIN[] =
    "{\"task\":" TASK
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
  /* a name that is no window's */
  static const char ODD[] =
    "{\"task\":{\"name\":\"w1_h0badf00d\",\"task\":{\"frames\":[1]}}}";
  ft_err error;
  CHECK(qx_plan_task(ODD, strlen(ODD), &error) == NULL);
}

static void test_band(void) {
  /* 1730 ppi bin 2: 7 lines of margin; the crop 1000 um in */
  const double numbers[8] = {1730, 2, 0, 0, 1000, 2000, 3000, 4000};
  CHECK(is_text(qx_plan_band(numbers, NULL),
                "{\"y0\":129,\"ny\":287,\"x0\":68,\"nx\":204}"));
  const double odd[8] = {1730, 0, 0, 0, 0, 0, 1, 1};
  ft_err error;
  CHECK(qx_plan_band(odd, &error) == NULL);
}

static void test_sharp(void) {
  static const char SHARP[] = "[[-10,0.1],[0,null],[10,0.3]]";
  qx_plan_sharp sharp;
  CHECK(qx_plan_sharp_read(SHARP, strlen(SHARP), &sharp, NULL) == 0);
  CHECK(sharp.count == 3 && sharp.best == 0.3 && isnan(sharp.scores[1]));
  qx_plan_sharp_free(&sharp);
  CHECK(qx_plan_sharp_read("[]", 2, &sharp, NULL) == 0);
  CHECK(sharp.count == 0 && sharp.best == -INFINITY);
  qx_plan_sharp_free(&sharp);
  CHECK(qx_plan_found_offset("{\"peak\":-2.5}", 13) == -2);
}

static void test_after(void) {
  static const char FOUND[] =
    "{\"peak\":4.5,\"top\":0.25,\"width\":1.1,\"crops\":3}";
  static const char SOFT[] =
    "{\"peak\":30,\"top\":0.4,\"width\":0,\"off\":25,\"dof\":41,\"soft\":1}";
  CHECK(is_text(qx_plan_after(SOFT, strlen(SOFT), 0.3, 0.25, FOUND,
                              strlen(FOUND), "frame 3", NULL),
                "{\"say\":\"frame 3: its focus was off by 25 steps (more "
                "than DOF95/2 = 21): soft, rescan it\",\"peak\":30,"
                "\"top\":0.40000000000000002,\"width\":1.1000000000000001,"
                "\"crops\":3}"));
  /* in focus: the band's own score */
  static const char SHARP[] =
    "{\"peak\":5,\"top\":0.4,\"width\":0.9,\"off\":0,\"dof\":41,\"soft\":0}";
  CHECK(is_text(qx_plan_after(SHARP, strlen(SHARP), 0.3, 0.25, FOUND,
                              strlen(FOUND), "frame 3", NULL),
                "{\"say\":\"\",\"peak\":5,\"top\":0.29999999999999999,"
                "\"width\":0.90000000000000002,\"crops\":3}"));
  /* the band over twice the best crop; none: kept as found */
  static const char WANT[] =
    "{\"say\":\"\",\"peak\":4.5,\"top\":0.25,\"width\":1.1000000000000001,"
    "\"crops\":3}";
  CHECK(is_text(qx_plan_after(SHARP, strlen(SHARP), 0.6, 0.25, FOUND,
                              strlen(FOUND), "frame 3", NULL),
                WANT));
  CHECK(is_text(qx_plan_after("{\"none\":1}", 10, NAN, 0.25, FOUND,
                              strlen(FOUND), "frame 3", NULL),
                WANT));
}

static void test_answer(void) {
  static const char PEAK[] =
    "{\"peak\":-0.4,\"top\":0.5,\"width\":1,\"crops\":1,\"step\":5,"
    "\"stats\":\"s\"}";
  CHECK(is_text(qx_plan_answer(PEAK, strlen(PEAK), 0, 1730, 2, "frame 1", NULL),
                "{\"peak\":-0.40000000000000002,\"top\":0.5,\"width\":1,"
                "\"crops\":1,\"step\":5,\"stats\":\"s\",\"offset\":-0,"
                "\"half\":0,\"focus\":{\"offset\":-0,\"scale\":3460,"
                "\"source\":\"search\"},\"say\":\"frame 1 \xc2\xb7 focus 0 "
                "(1 crop)\"}"));
  static const char MORE[] = "{\"peak\":12.5,\"crops\":4}";
  char* more =
    qx_plan_answer(MORE, strlen(MORE), 41, 1730, 1, "frames 1, 2", NULL);
  CHECK(strstr(more,
               "\"say\":\"frames 1, 2 \xc2\xb7 focus +13 (4 crops) "
               "\xc2\xb7 DOF \xc2\xb1"
               "21 steps\"") != NULL);
  free(more);
  static const char NONE[] = "{\"none\":\"flat\",\"edge\":0}";
  CHECK(
    is_text(qx_plan_answer(NONE, strlen(NONE), 41, 1730, 1, "frame 1", NULL),
            "{\"none\":\"flat\",\"edge\":0,\"say\":\"frame 1: no focus "
            "peak (flat): not scanned; Confirm sends them again\"}"));
  static const char NEXT[] = "{\"next\":20,\"step\":5}";
  CHECK(is_text(
    qx_plan_answer(NEXT, strlen(NEXT), 41, 1730, 1, "frame 1", NULL), NEXT));
}

static void test_names_and_cut(void) {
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
  CHECK(qx_plan_split_cut(10, 20, 15, NAN, NAN, 1) == 15);
  CHECK(qx_plan_split_cut(10, 20, 0, 1, 12, 1) == 12);
  CHECK(qx_plan_split_cut(10, 20, 30, 2, 12, 1) == 20);
  CHECK(qx_plan_split_cut(10, 20, 10, 1, 30, 1) == 20);
}

int main(void) {
  test_js_numbers();
  test_sizes();
  test_dofs();
  test_task();
  test_band();
  test_sharp();
  test_after();
  test_answer();
  test_names_and_cut();
  return TEST_DONE();
}
