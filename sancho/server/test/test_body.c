/* SPDX-License-Identifier: GPL-2.0-or-later */
/* body.c: the task, focus and stats bodies read strictly (every shape
 * the page sends, every refusal's text pinned), the canonical task line,
 * the snapshot and session written. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "body.h"
#include "test/ftest.h"

static char g_reason[BODY_REASON_MAX];

/* text parsed as a task: 0, or -1 with g_reason */
static int32_t parse(const char* text, sc_task* task) {
  return body_parse_task(text, strlen(text), task, g_reason);
}

/* text refused as a task, with exactly reason */
static void expect_refused(const char* text, const char* reason) {
  sc_task task;
  CHECK(parse(text, &task) == -1);
  if(strcmp(g_reason, reason) != 0) {
    fprintf(stderr, "for %s\n  got  %s\n  want %s\n", text, g_reason, reason);
  }
  CHECK(strcmp(g_reason, reason) == 0);
}

/* the spec's example (section 3) */
static const char* const SHARE =
  "{\"strip\":\"webtest\",\"kind\":\"share\",\"name\":\"w03\",\n"
  " \"window\":{\"x\":1200,\"y\":38500,\"w\":24600,\"h\":37000,\"ppi\":3200,"
  "\"bin\":1},\n"
  " \"focus\":{\"offset\":-1180},\"frames\":[3,4],\"then\":\"wait\"}";

static void test_share(void) {
  sc_task task;
  CHECK(parse(SHARE, &task) == 0);
  CHECK(strcmp(task.strip, "webtest") == 0);
  CHECK(task.kind == SC_TASK_SHARE);
  CHECK(strcmp(task.name, "w03") == 0);
  CHECK(task.window.x_um == 1200 && task.window.y_um == 38500);
  CHECK(task.window.w_um == 24600 && task.window.h_um == 37000);
  CHECK(task.window.ppi == 3200 && task.window.bin == 1);
  CHECK(task.window.focus_offset == 0);
  CHECK(task.focus.form == SC_FOCUS_OFFSET && task.focus.offset == -1180);
  CHECK(strcmp(task.frames, "3,4") == 0);
  CHECK(task.then == SC_THEN_WAIT);
  CHECK(task.dir[0] == 0);
  /* the canonical line: one line, keys in order */
  CHECK(strcmp(task.body,
               "{\"strip\":\"webtest\",\"kind\":\"share\",\"name\":\"w03\","
               "\"window\":{\"x\":1200,\"y\":38500,\"w\":24600,\"h\":37000,"
               "\"ppi\":3200,\"bin\":1},\"focus\":{\"offset\":-1180},"
               "\"frames\":[3,4],\"then\":\"wait\"}") == 0);
  /* the line reads back as the same task */
  sc_task again;
  CHECK(parse(task.body, &again) == 0);
  CHECK(memcmp(&again, &task, sizeof task) == 0);
}

static void test_sweep_preview_archive(void) {
  sc_task task;
  CHECK(parse("{\"then\":\"home\",\"focus\":{\"crop\":{\"h\":1000,\"w\":2000,"
              "\"y\":5000,\"x\":5000},\"sweep\":[-500,0,500]},\"name\":\"a\","
              "\"window\":{\"bin\":0,\"ppi\":1000,\"h\":1000,\"w\":2000,"
              "\"y\":5000,\"x\":5000},\"kind\":\"share\",\"strip\":\"s\"}",
              &task) == 0);
  CHECK(task.focus.form == SC_FOCUS_SWEEP && task.focus.sweep_count == 3);
  CHECK(task.focus.sweep[0] == -500 && task.focus.sweep[2] == 500);
  CHECK(task.focus.crop_x_um == 5000 && task.focus.crop_h_um == 1000);
  CHECK(task.frames[0] == 0);
  CHECK(strcmp(task.body,
               "{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"a\","
               "\"window\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":1000,"
               "\"ppi\":1000,\"bin\":0},\"focus\":{\"sweep\":[-500,0,500],"
               "\"crop\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":1000}},"
               "\"frames\":[],\"then\":\"home\"}") == 0);

  CHECK(parse("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"strip\","
              "\"then\":\"home\"}",
              &task) == 0);
  CHECK(task.kind == SC_TASK_PREVIEW && task.focus.form == SC_FOCUS_NONE);
  CHECK(strcmp(task.body,
               "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":"
               "\"strip\",\"frames\":[],\"then\":\"home\"}") == 0);

  CHECK(parse("{\"strip\":\"s\",\"kind\":\"archive\",\"name\":\"f3\","
              "\"dir\":\"arc/roll-12\",\"window\":{\"x\":0,\"y\":0,\"w\":1,"
              "\"h\":1,\"ppi\":3150,\"bin\":2},\"focus\":{\"offset\":0},"
              "\"out\":\"local\",\"frames\":[3],\"then\":\"home\"}",
              &task) == 0);
  CHECK(task.kind == SC_TASK_ARCHIVE && strcmp(task.dir, "arc/roll-12") == 0);
  CHECK(strstr(task.body, "\"name\":\"f3\",\"dir\":\"arc/roll-12\",") != NULL);
  /* escapes in, escaped out (sc_queue_add refuses the name later) */
  CHECK(parse("{\"strip\":\"s\\\"q\",\"kind\":\"preview\",\"name\":\"a\\\\b\","
              "\"then\":\"home\"}",
              &task) == 0);
  CHECK(strcmp(task.strip, "s\"q") == 0 && strcmp(task.name, "a\\b") == 0);
  CHECK(strncmp(task.body, "{\"strip\":\"s\\\"q\",", 16) == 0);
}

/* the archive keys conn and note: read, then written right after focus;
 * out is local only and explicit, and exactly one of the two */
static void test_archive_conn_and_note(void) {
  static const char* const LINE =
    "{\"strip\":\"a\",\"kind\":\"archive\",\"name\":\"01\",\"dir\":\"a\","
    "\"window\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":1000,\"ppi\":1000,"
    "\"bin\":0},\"focus\":{\"offset\":0},\"conn\":\"home\","
    "\"note\":\"frame=1 tilt=0.140\",\"frames\":[1],\"then\":\"home\"}";
  sc_task task;
  CHECK(parse(LINE, &task) == 0);
  CHECK(task.output == SC_OUTPUT_CONNECTION &&
        strcmp(task.connection, "home") == 0);
  CHECK(strcmp(task.note, "frame=1 tilt=0.140") == 0);
  CHECK(strcmp(task.body, LINE) == 0);
  sc_task again;
  CHECK(parse(task.body, &again) == 0);
  CHECK(memcmp(&again, &task, sizeof task) == 0);
  /* out local is written explicitly (the server/CLI's) */
  CHECK(parse("{\"strip\":\"a\",\"kind\":\"archive\",\"name\":\"01\","
              "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":3150,"
              "\"bin\":2},\"focus\":{\"offset\":0},\"out\":\"local\","
              "\"then\":\"home\"}",
              &task) == 0);
  CHECK(task.output == SC_OUTPUT_LOCAL && task.note[0] == 0);
  CHECK(task.connection[0] == 0);
  CHECK(strstr(task.body, "\"out\":\"local\"") != NULL);
  expect_refused("{\"out\":\"cloud\"}",
                 "out: local (a target task names conn)");
  expect_refused("{\"conn\":\"Home\"}", "conn: [a-z0-9-], 1..31");
  expect_refused("{\"note\":\"a\\\"b\"}",
                 "note: 1..127 of A-Z a-z 0-9 space . , = _ + -");
  expect_refused("{\"note\":\"\"}",
                 "note: 1..127 of A-Z a-z 0-9 space . , = _ + -");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"a\",\"then\":\"home\","
    "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":1000,\"bin\":0},"
    "\"focus\":{\"offset\":0},\"out\":\"local\"}",
    "out: archive tasks only");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"a\",\"then\":\"home\","
    "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":1000,\"bin\":0},"
    "\"focus\":{\"offset\":0},\"conn\":\"home\"}",
    "conn: archive tasks only");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"a\",\"then\":\"home\","
    "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":1000,\"bin\":0},"
    "\"focus\":{\"offset\":0},\"note\":\"frame=1\"}",
    "note: archive tasks only");
  /* an archive task has exactly one: conn or out=local (no default) */
  expect_refused(
    "{\"strip\":\"a\",\"kind\":\"archive\",\"name\":\"01\","
    "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":3150,"
    "\"bin\":2},\"focus\":{\"offset\":0},\"then\":\"home\"}",
    "conn: one of out=local or conn");
  expect_refused(
    "{\"strip\":\"a\",\"kind\":\"archive\",\"name\":\"01\","
    "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":3150,"
    "\"bin\":2},\"focus\":{\"offset\":0},\"out\":\"local\","
    "\"conn\":\"home\",\"then\":\"home\"}",
    "conn: not with out=local");
}

static void test_refusals(void) {
  expect_refused("", "bad JSON at byte 0");
  expect_refused("[]", "bad JSON at byte 0");
  expect_refused("{\"strip\":\"s\"", "bad JSON at byte 12");
  expect_refused("{\"strip\":\"s\"} x", "bad JSON at byte 14");
  expect_refused("{\"strip\":\"s\",}", "bad JSON at byte 13");
  expect_refused("{\"nope\":1}", "unknown key \"nope\"");
  expect_refused("{\"strip\":\"a\",\"strip\":\"b\"}", "key \"strip\" twice");
  expect_refused("{\"strip\":true}", "bad JSON at byte 9");
  expect_refused("{\"strip\":\"a\\nb\"}",
                 "strip: only \\\" and \\\\ are escapes");
  expect_refused("{\"strip\":\"a\tb\"}", "strip: printable ASCII only");
  expect_refused(
    "{\"strip\":\"0123456789012345678901234567890123456789012345678"
    "9012345678901234\"}",
    "strip: too long");
  expect_refused("{\"kind\":\"scan\"}",
                 "kind: preview, share, archive or focus");
  expect_refused("{\"then\":\"later\"}", "then: wait or home");
  expect_refused("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\"}",
                 "needs then");
  expect_refused("{\"kind\":\"preview\",\"name\":\"a\",\"then\":\"home\"}",
                 "needs strip");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"a\","
    "\"then\":\"home\",\"focus\":{\"offset\":0}}",
    "needs window");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"share\",\"name\":\"a\","
    "\"then\":\"home\",\"window\":{\"x\":0,\"y\":0,\"w\":1,"
    "\"h\":1,\"ppi\":1000,\"bin\":0}}",
    "needs focus");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\","
    "\"then\":\"home\",\"focus\":{\"offset\":0}}",
    "preview: no window and no focus");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\","
    "\"then\":\"home\",\"dir\":\"x\"}",
    "dir: archive tasks only");
  /* a focus crop's file name (<name>_f<k>) is no task's name: its files
   * would be another task's crops */
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"w01_f1\","
    "\"then\":\"home\"}",
    "name: not <name>_f<number> (a focus crop's)");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a_f12\","
    "\"then\":\"home\"}",
    "name: not <name>_f<number> (a focus crop's)");
  sc_task task;
  CHECK(parse("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a_f\","
              "\"then\":\"home\"}",
              &task) == 0);
  CHECK(parse("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a_f1b\","
              "\"then\":\"home\"}",
              &task) == 0);
  CHECK(parse("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"f1\","
              "\"then\":\"home\"}",
              &task) == 0);
  expect_refused("{\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":1}}",
                 "window: needs bin");
  expect_refused("{\"window\":{\"x\":1.5}}", "x: a whole number");
  expect_refused("{\"window\":{\"x\":2147483648}}", "x: out of range");
  expect_refused("{\"window\":{\"x\":-2147483649}}", "x: out of range");
  expect_refused("{\"window\":{\"x\":01}}", "bad JSON at byte 17");
  expect_refused("{\"window\":{\"x\":-}}", "bad JSON at byte 16");
  expect_refused("{\"focus\":{\"offset\":99999999999999999999}}",
                 "offset: out of range");
  expect_refused("{\"focus\":{\"offset\":1,\"sweep\":[1]}}",
                 "focus: {\"offset\":N} or {\"sweep\":[..],\"crop\":{..}}");
  expect_refused("{\"focus\":{\"sweep\":[1]}}",
                 "focus: {\"offset\":N} or {\"sweep\":[..],\"crop\":{..}}");
  expect_refused(
    "{\"focus\":{\"sweep\":[],\"crop\":{\"x\":0,\"y\":0,\"w\":1,"
    "\"h\":1}}}",
    "sweep: at least one offset");
  expect_refused("{\"focus\":{\"sweep\":[1,2,3,4,5,6,7,8,9]}}",
                 "sweep: at most 8 numbers");
  expect_refused(
    "{\"focus\":{\"crop\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,"
    "\"ppi\":1}}}",
    "unknown key \"ppi\"");
  expect_refused("{\"frames\":[-1]}", "frames: out of range");
  expect_refused("{\"frames\":[10000]}", "frames: out of range");
  expect_refused(
    "{\"frames\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,"
    "19,20,21,22,23,24,25]}",
    "frames: too many");
}

static void test_focus_and_stats(void) {
  sc_focus answer;
  CHECK(body_parse_focus("{\"offset\":-620}", 15, &answer, g_reason) == 0);
  CHECK(answer.form == SC_FOCUS_OFFSET && answer.offset == -620);
  const char* sweep = " { \"sweep\" : [ -250 , 250 ] } ";
  CHECK(body_parse_focus(sweep, strlen(sweep), &answer, g_reason) == 0);
  CHECK(answer.form == SC_FOCUS_SWEEP && answer.sweep_count == 2);
  CHECK(answer.sweep[0] == -250 && answer.sweep[1] == 250);
  const char* with_crop =
    "{\"sweep\":[1],\"crop\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1}}";
  CHECK(body_parse_focus(with_crop, strlen(with_crop), &answer, g_reason) ==
        -1);
  CHECK(strcmp(g_reason, "focus: {\"offset\":N} or {\"sweep\":[..]}") == 0);
  CHECK(body_parse_focus("{}", 2, &answer, g_reason) == -1);

  char stats[SC_LEDGER_STATS_MAX];
  const char* text = "{\"stats\":\"sharp=0.0412 peak=-620\"}";
  CHECK(body_parse_stats(text, strlen(text), stats, g_reason) == 0);
  CHECK(strcmp(stats, "sharp=0.0412 peak=-620") == 0);
  CHECK(body_parse_stats("{}", 2, stats, g_reason) == -1);
  CHECK(strcmp(g_reason, "needs stats") == 0);
  CHECK(body_parse_stats("{\"x\":\"1\"}", 9, stats, g_reason) == -1);
  CHECK(strcmp(g_reason, "unknown key \"x\"") == 0);
}

static void test_writers(void) {
  static sc_task_status tasks[2];
  memset(tasks, 0, sizeof tasks);
  tasks[0].id = 7;
  snprintf(tasks[0].strip, sizeof tasks[0].strip, "webtest");
  snprintf(tasks[0].name, sizeof tasks[0].name, "w03");
  snprintf(tasks[0].frames, sizeof tasks[0].frames, "3,4");
  tasks[0].kind = SC_TASK_SHARE;
  tasks[0].state = SC_TASK_WAITING;
  tasks[0].crops_done = 5;
  tasks[1].id = 8;
  snprintf(tasks[1].strip, sizeof tasks[1].strip, "webtest");
  snprintf(tasks[1].name, sizeof tasks[1].name, "strip");
  tasks[1].kind = SC_TASK_PREVIEW;
  tasks[1].state = SC_TASK_FAILED;
  snprintf(tasks[1].reason, sizeof tasks[1].reason, "say \"why\"");
  sc_queue_status status = {41, true, false, true};
  static char out[BODY_SNAPSHOT_MAX];
  int32_t length =
    body_write_snapshot(12, 99, tasks, 2, &status, out, sizeof out);
  const char* want =
    "{\"rev\":12,\"boot\":99,\"is_park_failed\":true,\"is_ledger_failed\":"
    "false,"
    "\"detached\":true,\"tasks\":[{\"id\":7,\"strip\":\"webtest\",\"kind\":"
    "\"share\","
    "\"name\":\"w03\",\"frames\":[3,4],\"state\":\"waiting\",\"reason\":\"\","
    "\"crops\":5},{\"id\":8,\"strip\":\"webtest\",\"kind\":\"preview\","
    "\"name\":\"strip\",\"frames\":[],\"state\":\"failed\","
    "\"reason\":\"say \\\"why\\\"\",\"crops\":0}]}";
  CHECK(strcmp(out, want) == 0);
  CHECK(length == (int32_t)strlen(want));
  /* too small: -1, empty */
  CHECK(body_write_snapshot(12, 99, tasks, 2, &status, out, 20) == -1);
  CHECK(out[0] == 0);
  CHECK(body_write_session(13, 99, true, 2, out, sizeof out) > 0);
  CHECK(strcmp(
          out,
          "{\"rev\":13,\"boot\":99,\"has_controller\":true,\"epoch\":2}") == 0);
  CHECK(body_write_string("a\"b\\c\n", out, sizeof out) == 15);
  CHECK(strcmp(out, "\"a\\\"b\\\\c\\u000a\"") == 0);
  /* every slot at its longest fits BODY_SNAPSHOT_MAX */
  static sc_task_status full[SC_QUEUE_SLOTS];
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    full[index].id = UINT32_MAX;
    memset(full[index].strip, '"', SC_TASK_NAME_MAX - 1);
    memset(full[index].name, '"', SC_TASK_NAME_MAX - 1);
    memset(full[index].frames, '1', SC_TASK_FRAMES_MAX - 1);
    memset(full[index].reason, '\n', SC_REASON_MAX - 1);
    full[index].crops_done = UINT32_MAX;
  }
  CHECK(body_write_snapshot(UINT64_MAX, UINT32_MAX, full, SC_QUEUE_SLOTS,
                            &status, out, sizeof out) > 0);
}

/* kind focus: a sweep's keys, read and written back */
static void test_focus_kind(void) {
  sc_task task;
  const char* text =
    "{\"strip\":\"a\",\"kind\":\"focus\",\"name\":\"b07\","
    "\"window\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":1000,"
    "\"ppi\":1000,\"bin\":0},\"focus\":{\"sweep\":[-500,0,500],"
    "\"crop\":{\"x\":5000,\"y\":5000,\"w\":2000,\"h\":500}},"
    "\"frames\":[],\"then\":\"wait\"}";
  CHECK(parse(text, &task) == 0);
  CHECK(task.kind == SC_TASK_FOCUS && task.focus.form == SC_FOCUS_SWEEP);
  CHECK(strcmp(task.body, text) == 0);
  expect_refused(
    "{\"strip\":\"a\",\"kind\":\"focus\",\"name\":\"b\","
    "\"then\":\"home\"}",
    "needs window");
}

int main(void) {
  test_share();
  test_sweep_preview_archive();
  test_archive_conn_and_note();
  test_refusals();
  test_focus_and_stats();
  test_writers();
  test_focus_kind();
  return TEST_DONE();
}
