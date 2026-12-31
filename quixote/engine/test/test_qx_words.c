/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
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

static void test_the_stored_microcode_can_be_sent_to_a_running_scanner(void) {
  const char* t =
    "{\"scanner\":\"microcode\",\"stored\":{\"version\":\"3.06\"},"
    "\"state\":\"idle\",\"error\":null}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "why_not_send", ""));
  CHECK(said(s, "last_failure", ""));
  free(s);
  t =
    "{\"scanner\":\"microcode\",\"stored\":{\"version\":\"3.06\"},"
    "\"state\":\"failed\",\"error\":\"it kept running\"}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "outcome", "runs"));
  CHECK(said(s, "last_failure", "it kept running"));
  free(s);
}

static void test_why_the_microcode_cannot_be_sent(void) {
  const char* t = "{\"scanner\":\"microcode\",\"stored\":null}";
  char* s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "why_not_send",
             "No microcode is stored: choose one before sending it."));
  free(s);
  t = "{\"scanner\":\"none\",\"stored\":{\"version\":\"3.06\"}}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "why_not_send",
             "The scanner does not run its microcode now: the next scan "
             "uploads the stored one by itself."));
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

static void test_an_unknown_microcod_3xx_asks_for_the_phrase(void) {
  static const char* NAMES[] = {"MICROCOD.3XX", "microcod.3xx"};
  ft_microcode_match match = {FT_MICROCODE_UNKNOWN, "ab12", NULL};
  for(size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
    char* s = qx_words_microcode_picked(&match, 65536, NAMES[i]);
    CHECK(said(s, "result", "unverified"));
    char refusal[512];
    snprintf(refusal, sizeof refusal,
             "%s is not a microcode this page knows (sha256 ab12): not sent, "
             "an untested microcode could drive the scanner wrong. Please "
             "report the sha256 with your FlexColor version and scanner "
             "model.",
             NAMES[i]);
    CHECK(said(s, "refusal", refusal));
    CHECK(said(s, "phrase",
               "I UNDERSTAND THE RISK, CONTINUE UPLOADING UNVERIFIED SCANNER "
               "FIRMWARE"));
    CHECK(said(s, "warning",
               "This MICROCOD.3XX is not a microcode this page knows (sha256 "
               "ab12). It may be modified. Uploading unverified firmware to "
               "your scanner is entirely at your own risk: it may drive the "
               "scanner wrong or damage it. To upload it anyway, type the "
               "sentence below exactly."));
    free(s);
  }
  char* s = qx_words_microcode_picked(&match, 65536, "MICROCOD.3XX.bak");
  CHECK(said(s, "result", "unknown"));
  free(s);
}

int main(void) {
  test_microcode_needed_when_the_loader_has_nothing_stored();
  test_microcode_needed_when_the_loader_upload_failed();
  test_microcode_not_needed_when_the_loader_has_a_stored_one();
  test_microcode_stored_missing_is_not_needed_only_stored_null();
  test_microcode_stored_version_null_shows_nothing();
  test_microcode_uploading_is_needed_and_waits();
  test_microcode_runs_when_the_scanner_answers_with_it();
  test_the_stored_microcode_can_be_sent_to_a_running_scanner();
  test_why_the_microcode_cannot_be_sent();
  test_microcode_sent_refusals_by_http_status();
  test_microcode_sent_202_is_accepted();
  test_microcode_picked_refusals_name_the_file_and_sha256();
  test_an_unknown_microcod_3xx_asks_for_the_phrase();
  return TEST_DONE();
}
