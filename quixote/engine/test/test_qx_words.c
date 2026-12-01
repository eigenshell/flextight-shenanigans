/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_words.h"
#include "test/ftest.h"

static int said(const char* json, const char* dotted_key_path,
                const char* want) {
  qx_json* value = json ? qx_json_parse(json, strlen(json), NULL) : NULL;
  const qx_json* at = value;
  char key[64];
  for(const char* p = dotted_key_path; at != NULL && *p != '\0';) {
    size_t length = strcspn(p, ".");
    memcpy(key, p, length);
    key[length] = '\0';
    at = qx_json_get(at, key);
    p += length + (p[length] == '.');
  }
  int same = qx_json_string_is(at, want);
  if(same == 0) fprintf(stderr, "%s: %s\n", dotted_key_path, json);
  qx_json_free(value);
  return same;
}

static int said_bool(const char* json, const char* key, bool want_true) {
  qx_json* value = qx_json_parse(json, strlen(json), NULL);
  const qx_json* at = qx_json_get(value, key);
  int same = at != NULL && at->type == QX_JSON_BOOL && at->is_true == want_true;
  if(same == 0) fprintf(stderr, "%s: %s\n", key, json);
  qx_json_free(value);
  return same;
}

static char* view(const char* status, const char* running) {
  return qx_words_update_view(status, strlen(status), running);
}

static const char* const OFFER =
  "{\"current\":\"1.2.0\",\"current_build\":40,"
  "\"channel\":\"main\",\"available\":{\"version\":"
  "\"1.3.0\",\"build\":41,\"size\":1250000,\"changelog\":"
  "\"- one\\n\\n- two\\r\\n\"},\"state\":\"idle\","
  "\"progress\":0,\"error\":null}";

static void test_update_up_to_date(void) {
  char* v = view(
    "{\"current\":\"1.2.0\",\"current_build\":40,"
    "\"channel\":\"release\",\"available\":null,"
    "\"state\":\"idle\",\"progress\":0,\"error\":null}",
    "");
  CHECK(said(v, "state", "up to date"));
  CHECK(said(v, "notice", ""));
  CHECK(said(v, "running", "1.2.0 (build 40)"));
  CHECK(said(v, "channel", "release"));
  CHECK(said(v, "size", ""));
  CHECK(said(v, "install", "Install"));
  CHECK(said_bool(v, "can_install", 0));
  CHECK(said_bool(v, "settled", 1));
  CHECK(said_bool(v, "active", 0));
  CHECK(said(v, "why.away",
             "another device controls the scanner (Take "
             "over)"));
  CHECK(said(v, "why.busy", ""));
  CHECK(v != NULL && strstr(v, "\"changelog\":[]") != NULL);
  free(v);
}

static void test_update_offer_can_install_only_when_idle(void) {
  char* v = view(OFFER, "");
  CHECK(said(v, "state", "update 1.3.0 available"));
  CHECK(said(v, "notice", "update 1.3.0 available"));
  CHECK(said(v, "install", "Install 1.3.0"));
  CHECK(said_bool(v, "can_install", 1));
  CHECK(said(v, "why.idle", ""));
  CHECK(said(v, "why.busy",
             "a scan is queued or running: install when the "
             "scanner is idle"));
  free(v);
}

static void test_update_size_to_fixed_takes_the_larger_tenth_on_a_tie(void) {
  char* v = view(OFFER, "");
  CHECK(said(v, "size", "build 41, 1.3 MB"));
  free(v);
}

static void test_update_changelog_splits_at_newline_drops_empty_keeps_cr(void) {
  char* v = view(OFFER, "");
  CHECK(v != NULL &&
        strstr(v, "\"changelog\":[\"- one\",\"- two\\u000d\"]") != NULL);
  free(v);
}

static void test_update_notice_when_sancho_runs_another_version(void) {
  char* v = view(OFFER, "1.3.0");
  CHECK(said(v, "notice",
             "Scanner runs 1.3.0: the page reloads after this "
             "scan"));
  free(v);
}

static void test_update_downloading_older_build_shows_whole_percent_in_kb(
  void) {
  char* v = view(
    "{\"current\":\"1.2.0\",\"current_build\":40,\"available\":"
    "{\"version\":\"1.1.0\",\"build\":39,\"size\":999001},"
    "\"state\":\"downloading\",\"progress\":333000}",
    "");
  CHECK(said(v, "state", "downloading 1.1.0: 33 %"));
  CHECK(said(v, "size", "build 39, 1000 KB"));
  CHECK(said_bool(v, "moving", 1));
  CHECK(said_bool(v, "active", 1));
  CHECK(said_bool(v, "settled", 0));
  CHECK(v != NULL && strstr(v, "\"max\":999001,\"value\":333000") != NULL);
  free(v);
}

static void test_update_an_older_build_is_a_downgrade(void) {
  char* v = view(
    "{\"current_build\":40,\"available\":{\"version\":\"1.1.0\","
    "\"build\":39,\"size\":2000000},\"state\":\"idle\"}",
    "");
  CHECK(said(v, "state", "downgrade to 1.1.0 available"));
  CHECK(said(v, "size", "build 39, 2.0 MB"));
  CHECK(said(v, "running", "undefined (build 40)"));
  free(v);
}

static void test_update_failed_is_settled_and_asks_to_check_again(void) {
  char* v = view(
    "{\"available\":{\"version\":\"2\",\"size\":5},\"state\":"
    "\"failed\",\"error\":\"digest\"}",
    "");
  CHECK(said(v, "state", "failed: digest"));
  CHECK(said(v, "why.idle", "Check now, then Install again"));
  CHECK(said(v, "why.busy", "Check now, then Install again"));
  CHECK(said(v, "size", "build undefined, 1 KB"));
  CHECK(said_bool(v, "settled", 1));
  CHECK(said_bool(v, "can_install", 0));
  free(v);
}

static void test_update_active_while_checking_moving_or_ready(void) {
  char* v = view("{\"channel\":\"main\",\"state\":\"checking\"}", "");
  CHECK(said(v, "state", "checking the main channel"));
  CHECK(said(v, "notice", "checking the main channel"));
  CHECK(said_bool(v, "active", 1));
  CHECK(said_bool(v, "moving", 0));
  free(v);
  v = view("{\"available\":{\"version\":\"3\"},\"state\":\"ready\"}", "");
  CHECK(said(v, "state",
             "3 installed: Scanner restarts once the scanner is "
             "idle"));
  CHECK(said_bool(v, "active", 1));
  free(v);
}

static void test_update_percent_is_0_without_a_size_or_with_size_0(void) {
  char* v = view(
    "{\"available\":{\"version\":\"3\",\"size\":0},\"state\":"
    "\"verifying\",\"progress\":7}",
    "");
  CHECK(said(v, "state", "verifying 3: 0 %"));
  CHECK(said_bool(v, "moving", 1));
  free(v);
  v = view(
    "{\"available\":{\"version\":\"3\"},\"state\":\"verifying\","
    "\"progress\":7}",
    "");
  CHECK(said(v, "state", "verifying 3: 0 %"));
  free(v);
}

static void test_update_progress_reads_as_js_number_null_0_true_1_text_nan(
  void) {
  char* v = view(
    "{\"available\":{\"version\":\"3\",\"size\":100},\"state\":"
    "\"downloading\",\"progress\":null}",
    "");
  CHECK(said(v, "state", "downloading 3: 0 %"));
  free(v);
  v = view(
    "{\"available\":{\"version\":\"3\",\"size\":100},\"state\":"
    "\"downloading\",\"progress\":true}",
    "");
  CHECK(said(v, "state", "downloading 3: 1 %"));
  free(v);
  v = view(
    "{\"available\":{\"version\":\"3\",\"size\":100},\"state\":"
    "\"downloading\",\"progress\":\"50\"}",
    "");
  CHECK(said(v, "state", "downloading 3: NaN %"));
  free(v);
}

static void test_update_an_unknown_state_word_is_neither_idle_nor_failed(void) {
  char* v = view(
    "{\"available\":{\"version\":\"3\",\"build\":2},\"state\":\"paused\"}", "");
  CHECK(said(v, "state", "update 3 available"));
  CHECK(said_bool(v, "settled", 0));
  CHECK(said_bool(v, "can_install", 0));
  CHECK(said_bool(v, "active", 0));
  free(v);
}

static void test_update_text_that_is_not_json_reads_as_an_empty_answer(void) {
  char* v = view("not json", "");
  CHECK(said(v, "state", "up to date"));
  CHECK(said(v, "running", "undefined (build undefined)"));
  CHECK(v != NULL && strstr(v, "\"max\":null,\"value\":null") != NULL);
  free(v);
}

static void test_update_values_are_written_as_js_string_writes_them(void) {
  char* v = view("{\"current\":[\"a\",null,\"b\"],\"current_build\":1e21}", "");
  CHECK(said(v, "running", "a,,b (build 1e+21)"));
  free(v);
  v = view("{\"current\":{},\"current_build\":-0}", "");
  CHECK(said(v, "running", "[object Object] (build 0)"));
  free(v);
  v = view("{\"current\":0.000001,\"current_build\":1e-7}", "");
  CHECK(said(v, "running", "0.000001 (build 1e-7)"));
  free(v);
}

static void test_update_size_from_1e21_mb_is_written_as_js_string_does(void) {
  char* v = view(
    "{\"available\":{\"version\":\"3\",\"build\":2,\"size\":1e27},"
    "\"state\":\"idle\"}",
    "");
  CHECK(said(v, "size", "build 2, 1e+21 MB"));
  free(v);
}

static void test_microcode_needed_when_the_loader_has_nothing_stored(void) {
  const char* t =
    "{\"scanner\":\"loader\",\"stored\":null,"
    "\"state\":\"idle\",\"error\":null}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 1));
  CHECK(said(s, "outcome", "failed"));
  CHECK(said(s, "version", "none stored"));
  CHECK(said(s, "replace", "Choose\xe2\x80\xa6"));
  CHECK(said(s, "failed_pick",
             "the upload failed: the scanner did not start "
             "its microcode. Pick the file again to "
             "retry."));
  CHECK(s != NULL && strstr(s, "\"step\":null") != NULL);
  free(s);
}

static void test_microcode_needed_when_the_loader_upload_failed(void) {
  const char* t =
    "{\"scanner\":\"loader\",\"stored\":{\"version\":\"3.06\"},"
    "\"state\":\"failed\",\"error\":\"no answer\"}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 1));
  CHECK(said(s, "step.text",
             "the last upload failed: no answer. Pick the "
             "file again to retry."));
  CHECK(s != NULL && strstr(s, "\"is_error\":true") != NULL);
  CHECK(said(s, "failed_retry",
             "the upload failed: no answer. The file is "
             "stored: Try again sends it once more."));
  CHECK(said(s, "version", "3.06"));
  CHECK(said(s, "replace", "Replace"));
  free(s);
}

static void test_microcode_not_needed_when_the_loader_has_a_stored_one(void) {
  const char* t =
    "{\"scanner\":\"loader\",\"stored\":{\"version\":\"3.06\"},"
    "\"state\":\"idle\"}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 0));
  free(s);
}

static void test_microcode_stored_missing_is_not_needed_only_stored_null(void) {
  const char* t = "{\"scanner\":\"loader\",\"state\":\"idle\"}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 0));
  free(s);
}

static void test_microcode_stored_version_null_shows_nothing(void) {
  const char* t =
    "{\"scanner\":\"microcode\",\"stored\":{\"version\":null},"
    "\"state\":\"idle\"}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "version", ""));
  free(s);
}

static void test_microcode_uploading_is_needed_and_waits(void) {
  const char* t = "{\"scanner\":\"microcode\",\"state\":\"uploading\"}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 1));
  CHECK(said(s, "outcome", "wait"));
  CHECK(said(s, "step.text",
             "uploading the microcode to the "
             "scanner\xe2\x80\xa6"));
  CHECK(s != NULL && strstr(s, "\"is_error\":false") != NULL);
  free(s);
}

static void test_microcode_runs_when_the_scanner_answers_with_it(void) {
  const char* t = "{\"scanner\":\"microcode\",\"state\":\"idle\"}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "outcome", "runs"));
  free(s);
}

static void test_microcode_sent_refusals_by_http_status(void) {
  char* s =
    qx_words_microcode_sent(400, "{\"error\":\"size\",\"size\":12}", 26);
  CHECK(said_bool(s, "accepted", 0));
  CHECK(said(s, "refusal",
             "Scanner refused it: 12 bytes, not 65536. Please "
             "report it."));
  free(s);
  const char* t = "{\"error\":\"unknown\",\"sha256\":\"ab\"}";
  s = qx_words_microcode_sent(422, t, strlen(t));
  CHECK(said(s, "refusal",
             "Scanner refused it: sha256 ab is not on its known "
             "list. Please report it."));
  free(s);
  s = qx_words_microcode_sent(403, "{}", 2);
  CHECK(said(s, "refusal",
             "another device controls the scanner: Take over "
             "first"));
  free(s);
  s = qx_words_microcode_sent(409, "{}", 2);
  CHECK(said(s, "refusal",
             "the scanner is busy (a scan): try again when it "
             "is done"));
  free(s);
  s = qx_words_microcode_sent(500, "{\"error\":\"disk\"}", 16);
  CHECK(said(s, "refusal", "Scanner: 500 disk"));
  free(s);
  s = qx_words_microcode_sent(502, "{}", 2);
  CHECK(said(s, "refusal", "Scanner: 502"));
  free(s);
}

static void test_microcode_sent_202_is_accepted(void) {
  const char* t = "{\"stored\":{\"version\":\"3.06\"},\"uploading\":true}";
  char* s = qx_words_microcode_sent(202, t, strlen(t));
  CHECK(said_bool(s, "accepted", 1));
  CHECK(said_bool(s, "uploading", 1));
  CHECK(said(s, "refusal", ""));
  CHECK(said(s, "stored", "stored: 3.06"));
  CHECK(said(s, "runs", "the microcode runs: 3.06"));
  free(s);
}

static void test_microcode_picked_refusals_name_the_file_and_sha256(void) {
  ft_microcode_match match = {FT_MICROCODE_WRONG_SIZE, "ab12", NULL};
  char* s = qx_words_microcode_picked(&match, 10, "x \"y\".bin");
  CHECK(said(s, "result", "size"));
  CHECK(said(s, "refusal",
             "x \"y\".bin is 10 bytes, not 65536 (sha256 ab12): not the "
             "scanner's microcode. Pick MICROCOD.3XX; if this is the file "
             "from your FlexColor install, please report its size and "
             "sha256."));
  free(s);
  match.result = FT_MICROCODE_UNKNOWN;
  s = qx_words_microcode_picked(&match, 65536, "M");
  CHECK(said(s, "result", "unknown"));
  CHECK(said(s, "refusal",
             "M is not a microcode this page knows (sha256 ab12): not sent, "
             "an untested microcode could drive the scanner wrong. Please "
             "report the sha256 with your FlexColor version and scanner "
             "model."));
  free(s);
  match.result = FT_MICROCODE_OK;
  s = qx_words_microcode_picked(&match, 65536, "M");
  CHECK(said(s, "result", "ok"));
  CHECK(said(s, "refusal", ""));
  free(s);
}

int main(void) {
  test_update_up_to_date();
  test_update_offer_can_install_only_when_idle();
  test_update_size_to_fixed_takes_the_larger_tenth_on_a_tie();
  test_update_changelog_splits_at_newline_drops_empty_keeps_cr();
  test_update_notice_when_sancho_runs_another_version();
  test_update_downloading_older_build_shows_whole_percent_in_kb();
  test_update_an_older_build_is_a_downgrade();
  test_update_failed_is_settled_and_asks_to_check_again();
  test_update_active_while_checking_moving_or_ready();
  test_update_percent_is_0_without_a_size_or_with_size_0();
  test_update_progress_reads_as_js_number_null_0_true_1_text_nan();
  test_update_an_unknown_state_word_is_neither_idle_nor_failed();
  test_update_text_that_is_not_json_reads_as_an_empty_answer();
  test_update_values_are_written_as_js_string_writes_them();
  test_update_size_from_1e21_mb_is_written_as_js_string_does();
  test_microcode_needed_when_the_loader_has_nothing_stored();
  test_microcode_needed_when_the_loader_upload_failed();
  test_microcode_not_needed_when_the_loader_has_a_stored_one();
  test_microcode_stored_missing_is_not_needed_only_stored_null();
  test_microcode_stored_version_null_shows_nothing();
  test_microcode_uploading_is_needed_and_waits();
  test_microcode_runs_when_the_scanner_answers_with_it();
  test_microcode_sent_refusals_by_http_status();
  test_microcode_sent_202_is_accepted();
  test_microcode_picked_refusals_name_the_file_and_sha256();
  return TEST_DONE();
}
