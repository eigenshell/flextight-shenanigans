/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_body.h"
#include "test/ftest.h"

static char g_reason[SC_BODY_REASON_MAX];

static int32_t parse(const char* text, sc_task* task) {
  return sc_body_parse_task(text, strlen(text), task, g_reason);
}

static void expect_refused(const char* text, const char* reason) {
  sc_task task;
  CHECK(parse(text, &task) == -1);
  if(strcmp(g_reason, reason) != 0) {
    fprintf(stderr, "for %s\n  got  %s\n  want %s\n", text, g_reason, reason);
  }
  CHECK(strcmp(g_reason, reason) == 0);
}

static const char* const SCAN_TASK =
  "{\"strip\":\"webtest\",\"kind\":\"scan\",\"name\":\"w03\",\n"
  " \"window\":{\"x\":1200,\"y\":38500,\"w\":24600,\"h\":37000,\"ppi\":3200,"
  "\"bin\":1},\n"
  " \"focus\":{\"offset\":-1180},\"frames\":[3,4],\"then\":\"wait\",\"holder\":"
  "\"24x217\"}";

static void test_scan_task_every_field(void) {
  sc_task task;
  CHECK(parse(SCAN_TASK, &task) == 0);
  CHECK(strcmp(task.strip_label, "webtest") == 0);
  CHECK(task.kind == SC_TASK_SCAN);
  CHECK(strcmp(task.name, "w03") == 0);
  CHECK(task.window.x_um == 1200 && task.window.y_um == 38500);
  CHECK(task.window.w_um == 24600 && task.window.h_um == 37000);
  CHECK(task.window.ppi == 3200 && task.window.bin == 1);
  CHECK(task.window.focus_offset == 0);
  CHECK(task.focus.form == SC_FOCUS_OFFSET &&
        task.focus.offset_from_curve_steps == -1180);
  CHECK(strcmp(task.frames, "3,4") == 0);
  CHECK(task.then == SC_THEN_WAIT);
  CHECK(strcmp(task.holder, "24x217") == 0);
}

static void test_every_task_names_its_holder_and_only_a_preview_auto(void) {
  sc_task task;
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\","
    "\"then\":\"home\"}",
    "needs holder");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"a\","
    "\"then\":\"home\",\"holder\":\"auto\",\"window\":{\"x\":0,"
    "\"y\":0,\"w\":1,\"h\":1,\"ppi\":1000,\"bin\":0},"
    "\"focus\":{\"offset\":0}}",
    "scan: a holder id, not auto");
  expect_refused("{\"holder\":\"0123456789012345678901234567890123\"}",
                 "holder: too long");
  CHECK(parse("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\","
              "\"then\":\"home\",\"holder\":\"auto\"}",
              &task) == 0);
  CHECK(strcmp(task.holder, "auto") == 0);
}

static void test_exposure_reaches_the_window(void) {
  sc_task task;
  CHECK(parse(SCAN_TASK, &task) == 0);
  CHECK(task.window.exposure_x100_or_0_for_stock == 0);
  CHECK(parse("{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"a\","
              "\"then\":\"home\",\"holder\":\"24x217\",\"exposure\":200,"
              "\"window\":{\"x\":0,"
              "\"y\":0,\"w\":1,\"h\":1,\"ppi\":1000,\"bin\":0},"
              "\"focus\":{\"offset\":0}}",
              &task) == 0);
  CHECK(task.window.exposure_x100_or_0_for_stock == 200);
  CHECK(task.window.ppi == 1000);
}

static void test_sweep_preview(void) {
  sc_task task;
  CHECK(parse("{\"then\":\"home\",\"holder\":\"24x217\",\"focus\":{\"crop\":{"
              "\"h\":1000,\"w\":2000,"
              "\"y\":5000,\"x\":5000},\"sweep\":[-500,0,500]},\"name\":\"a\","
              "\"window\":{\"bin\":0,\"ppi\":1000,\"h\":1000,\"w\":2000,"
              "\"y\":5000,\"x\":5000},\"kind\":\"scan\",\"strip\":\"s\"}",
              &task) == 0);
  CHECK(task.focus.form == SC_FOCUS_SWEEP && task.focus.sweep_count == 3);
  CHECK(task.focus.sweep[0] == -500 && task.focus.sweep[2] == 500);
  CHECK(task.focus.crop_x_um == 5000 && task.focus.crop_h_um == 1000);
  CHECK(task.frames[0] == 0);

  CHECK(parse("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"strip\","
              "\"then\":\"home\",\"holder\":\"24x217\"}",
              &task) == 0);
  CHECK(task.kind == SC_TASK_PREVIEW && task.focus.form == SC_FOCUS_NONE);
}

static void test_quote_and_backslash_escapes_are_read(void) {
  sc_task task;
  CHECK(parse("{\"strip\":\"s\\\"q\",\"kind\":\"preview\",\"name\":\"a\\\\b\","
              "\"then\":\"home\",\"holder\":\"24x217\"}",
              &task) == 0);
  CHECK(strcmp(task.strip_label, "s\"q") == 0 &&
        strcmp(task.name, "a\\b") == 0);
}

static void test_archive_is_no_kind_and_dir_note_out_are_no_keys(void) {
  expect_refused(
    "{\"strip\":\"a\",\"kind\":\"archive\",\"name\":\"01\","
    "\"window\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1,\"ppi\":3150,"
    "\"bin\":2},\"focus\":{\"offset\":0},\"then\":\"home\",\"holder\":"
    "\"24x217\"}",
    "kind: preview or scan");
  expect_refused("{\"out\":\"local\"}", "unknown key \"out\"");
  expect_refused("{\"note\":\"frame=1\"}", "unknown key \"note\"");
  expect_refused("{\"dir\":\"x\"}", "unknown key \"dir\"");
}

static void test_every_refusal_text(void) {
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
  expect_refused("{\"kind\":\"share\"}", "kind: preview or scan");
  expect_refused("{\"kind\":\"focus\"}", "kind: preview or scan");
  expect_refused("{\"then\":\"later\"}", "then: wait or home");
  expect_refused("{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\"}",
                 "needs then");
  expect_refused(
    "{\"kind\":\"preview\",\"name\":\"a\",\"then\":\"home\",\"holder\":"
    "\"24x217\"}",
    "needs strip");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"a\","
    "\"then\":\"home\",\"holder\":\"24x217\",\"focus\":{\"offset\":0}}",
    "needs window");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"a\","
    "\"then\":\"home\",\"holder\":\"24x217\",\"window\":{\"x\":0,\"y\":0,\"w\":"
    "1,"
    "\"h\":1,\"ppi\":1000,\"bin\":0}}",
    "needs focus");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\","
    "\"then\":\"home\",\"holder\":\"24x217\",\"focus\":{\"offset\":0}}",
    "preview: no window, focus or exposure");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"a\","
    "\"then\":\"home\",\"holder\":\"24x217\",\"exposure\":200}",
    "preview: no window, focus or exposure");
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

static void test_focus(void) {
  sc_focus answer;
  CHECK(sc_body_parse_focus("{\"offset\":-620}", 15, &answer, g_reason) == 0);
  CHECK(answer.form == SC_FOCUS_OFFSET &&
        answer.offset_from_curve_steps == -620);
  const char* sweep = " { \"sweep\" : [ -250 , 250 ] } ";
  CHECK(sc_body_parse_focus(sweep, strlen(sweep), &answer, g_reason) == 0);
  CHECK(answer.form == SC_FOCUS_SWEEP && answer.sweep_count == 2);
  CHECK(answer.sweep[0] == -250 && answer.sweep[1] == 250);
  const char* with_crop =
    "{\"sweep\":[1],\"crop\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1}}";
  CHECK(sc_body_parse_focus(with_crop, strlen(with_crop), &answer, g_reason) ==
        -1);
  CHECK(strcmp(g_reason, "focus: {\"offset\":N} or {\"sweep\":[..]}") == 0);
  CHECK(sc_body_parse_focus("{}", 2, &answer, g_reason) == -1);
}

static void test_a_channel_body_holds_the_name_only(void) {
  char channel[SC_BODY_CHANNEL_MAX];
  const char* text = " { \"channel\" : \"main\" } ";
  CHECK(sc_body_parse_channel(text, strlen(text), channel, g_reason) == 0);
  CHECK(strcmp(channel, "main") == 0);
  CHECK(sc_body_parse_channel("{}", 2, channel, g_reason) == -1);
  CHECK(strcmp(g_reason, "needs channel") == 0);
  text = "{\"channel\":\"main\",\"x\":\"1\"}";
  CHECK(sc_body_parse_channel(text, strlen(text), channel, g_reason) == -1);
  CHECK(strcmp(g_reason, "unknown key \"x\"") == 0);
  text = "{\"channel\":\"0123456789abcdef\"}";
  CHECK(sc_body_parse_channel(text, strlen(text), channel, g_reason) == -1);
  CHECK(strcmp(g_reason, "channel: too long") == 0);
  CHECK(sc_body_parse_channel("{\"channel\":1}", 13, channel, g_reason) == -1);
}

static void test_writers(void) {
  static sc_task_status tasks[2];
  memset(tasks, 0, sizeof tasks);
  tasks[0].id = 7;
  snprintf(tasks[0].strip_label, sizeof tasks[0].strip_label, "webtest");
  snprintf(tasks[0].name, sizeof tasks[0].name, "w03");
  snprintf(tasks[0].frames, sizeof tasks[0].frames, "3,4");
  tasks[0].kind = SC_TASK_SCAN;
  tasks[0].state = SC_TASK_WAITING;
  tasks[0].crops_done = 5;
  tasks[1].id = 8;
  snprintf(tasks[1].strip_label, sizeof tasks[1].strip_label, "webtest");
  snprintf(tasks[1].name, sizeof tasks[1].name, "strip");
  tasks[1].kind = SC_TASK_PREVIEW;
  tasks[1].state = SC_TASK_FAILED;
  snprintf(tasks[1].reason, sizeof tasks[1].reason, "say \"why\"");
  sc_queue_status status = {41, true};
  static char out[4096];
  char piece[SC_BODY_SNAPSHOT_PIECE_MAX];
  int32_t n;
  size_t length = 0;
  n = sc_body_write_snapshot_head(12, 99, status.is_park_failed, piece);
  memcpy(out + length, piece, (size_t)n);
  length += (size_t)n;
  for(uint32_t index = 0; index < 2; index++) {
    n = sc_body_write_snapshot_task(&tasks[index], index == 0, piece);
    memcpy(out + length, piece, (size_t)n);
    length += (size_t)n;
  }
  n = sc_body_write_snapshot_tail(piece);
  memcpy(out + length, piece, (size_t)n);
  length += (size_t)n;
  out[length] = 0;
  const char* want =
    "{\"rev\":12,\"boot\":99,\"is_park_failed\":true,\"tasks\":[{"
    "\"id\":7,\"strip\":\"webtest\",\"kind\":\"scan\","
    "\"name\":\"w03\",\"frames\":[3,4],\"state\":\"waiting\",\"reason\":\"\","
    "\"crops\":5},{\"id\":8,\"strip\":\"webtest\",\"kind\":\"preview\","
    "\"name\":\"strip\",\"frames\":[],\"state\":\"failed\","
    "\"reason\":\"say \\\"why\\\"\",\"crops\":0}]}";
  CHECK(strcmp(out, want) == 0);
  CHECK(sc_body_write_snapshot_tail(piece) == 2 && strcmp(piece, "]}") == 0);
  CHECK(sc_body_write_session(13, 99, true, 2, out, sizeof out) > 0);
  CHECK(strcmp(
          out,
          "{\"rev\":13,\"boot\":99,\"has_controller\":true,\"epoch\":2}") == 0);
  CHECK(sc_body_write_string("a\"b\\c\n", out, sizeof out) == 15);
  CHECK(strcmp(out, "\"a\\\"b\\\\c\\u000a\"") == 0);
}

static void test_every_task_at_its_longest_fits_a_snapshot_piece(void) {
  char piece[SC_BODY_SNAPSHOT_PIECE_MAX];
  int32_t n;
  static sc_task_status full[SC_QUEUE_SLOTS];
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    full[index].id = UINT32_MAX;
    memset(full[index].strip_label, '"', SC_TASK_NAME_MAX - 1);
    memset(full[index].name, '"', SC_TASK_NAME_MAX - 1);
    memset(full[index].frames, '1', SC_TASK_FRAMES_TEXT_BYTES - 1);
    memset(full[index].reason, '\n', SC_REASON_TEXT_BYTES - 1);
    full[index].crops_done = UINT32_MAX;
  }
  CHECK(sc_body_write_snapshot_head(UINT64_MAX, UINT32_MAX, true, piece) > 0);
  uint32_t fitted = 0;
  for(uint32_t index = 0; index < SC_QUEUE_SLOTS; index++) {
    n = sc_body_write_snapshot_task(&full[index], index == 0, piece);
    fitted += n > 0 && (size_t)n < SC_BODY_SNAPSHOT_PIECE_MAX;
  }
  CHECK(fitted == SC_QUEUE_SLOTS);
}

static void test_ledger_oldest_first_and_the_longest_fits(void) {
  sc_ledger_record records[SC_LEDGER_TASKS];
  memset(records, 0, sizeof records);
  records[0].boot_id = 99;
  records[0].strip_label_hash = 0xE40C292Cu;
  records[0].task_id = 7;
  records[0].first_frame_or_0 = 3;
  records[0].task_kind = SC_TASK_SCAN;
  records[0].end_state = SC_TASK_DONE;
  records[0].end_reason = SC_END_NONE;
  records[0].flags = SC_LEDGER_FLAG_ENDED_WHOLE;
  records[1].boot_id = 99;
  records[1].strip_label_hash = 1;
  records[1].task_id = 8;
  records[1].first_frame_or_0 = 0;
  records[1].task_kind = SC_TASK_PREVIEW;
  records[1].end_state = SC_TASK_STOPPED;
  records[1].end_reason = SC_END_JOB_ENDED;
  static char out[SC_BODY_LEDGER_MAX];
  CHECK(sc_body_write_ledger(records, 0, out, sizeof out) == 2);
  CHECK(strcmp(out, "[]") == 0);
  int32_t length = sc_body_write_ledger(records, 2, out, sizeof out);
  const char* want =
    "[{\"boot\":99,\"id\":7,\"scan\":3826002220,\"kind\":\"scan\","
    "\"frame\":3,\"result\":\"done\",\"reason\":\"\",\"whole\":true},"
    "{\"boot\":99,\"id\":8,\"scan\":1,\"kind\":\"preview\",\"frame\":0,"
    "\"result\":\"stopped\",\"reason\":\"job ended\",\"whole\":false}]";
  CHECK(strcmp(out, want) == 0);
  CHECK(length == (int32_t)strlen(want));
  for(uint32_t index = 0; index < SC_LEDGER_TASKS; index++) {
    records[index].boot_id = UINT32_MAX;
    records[index].strip_label_hash = UINT32_MAX;
    records[index].task_id = UINT32_MAX;
    records[index].first_frame_or_0 = UINT16_MAX;
    records[index].task_kind = SC_TASK_PREVIEW;
    records[index].end_state = SC_TASK_STOPPED;
    records[index].end_reason = SC_END_QUEUE_STOPPED;
    records[index].flags = 0;
  }
  CHECK(sc_body_write_ledger(records, SC_LEDGER_TASKS, out, sizeof out) > 0);
  CHECK(sc_body_write_ledger(records, SC_LEDGER_TASKS, out, 20) == -1);
}

static void test_single_pass_is_an_optional_true_of_a_scan(void) {
  sc_task task;
  CHECK(parse(SCAN_TASK, &task) == 0 && task.is_single_pass == false);
#define SCAN_WITH(extra)                                                   \
  "{\"strip\":\"s\",\"kind\":\"scan\",\"name\":\"w03\",\"window\":{\"x\":" \
  "1200,\"y\":38500,\"w\":24600,\"h\":37000,\"ppi\":3200,\"bin\":1},"      \
  "\"focus\":{\"offset\":0},\"then\":\"wait\",\"holder\":\"24x217\"" extra "}"
  CHECK(parse(SCAN_WITH(",\"single_pass\": true"), &task) == 0);
  CHECK(task.is_single_pass);
  CHECK(task.client_keeps_calibrations_from_task_or_0 == 0);
  CHECK(parse(SCAN_WITH(",\"calibration\":12,\"single_pass\":true"), &task) ==
        0);
  CHECK(task.client_keeps_calibrations_from_task_or_0 == 12);
  expect_refused(SCAN_WITH(",\"single_pass\":1"),
                 "single_pass: true, or left out");
  expect_refused(SCAN_WITH(",\"single_pass\":tru"),
                 "single_pass: true, or left out");
  expect_refused(SCAN_WITH(",\"calibration\":12"),
                 "calibration: only with single_pass");
  expect_refused(SCAN_WITH(",\"single_pass\":true,\"calibration\":-1"),
                 "calibration: a task id");
  expect_refused(
    "{\"strip\":\"s\",\"kind\":\"preview\",\"name\":\"p\",\"then\":"
    "\"home\",\"holder\":\"auto\",\"single_pass\":true}",
    "single_pass: only for a scan");
}

int main(void) {
  test_single_pass_is_an_optional_true_of_a_scan();
  test_scan_task_every_field();
  test_every_task_names_its_holder_and_only_a_preview_auto();
  test_exposure_reaches_the_window();
  test_sweep_preview();
  test_quote_and_backslash_escapes_are_read();
  test_archive_is_no_kind_and_dir_note_out_are_no_keys();
  test_every_refusal_text();
  test_focus();
  test_a_channel_body_holds_the_name_only();
  test_writers();
  test_every_task_at_its_longest_fits_a_snapshot_piece();
  test_ledger_oldest_first_and_the_longest_fits();
  return TEST_DONE();
}
