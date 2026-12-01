/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_words: update.js's and microcode.js's words, pinned as the page's
 * JS said them (cross-checked in node against update.js and
 * microcode.js at 4d9f951). */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_words.h"
#include "test/ftest.h"

/* a member of a JSON text (keys joined by '.') is the string want */
static int said(const char* json, const char* path, const char* want) {
  qx_json* value = json ? qx_json_parse(json, strlen(json), NULL) : NULL;
  const qx_json* at = value;
  char key[64];
  for(const char* p = path; at != NULL && *p != '\0';) {
    size_t length = strcspn(p, ".");
    memcpy(key, p, length);
    key[length] = '\0';
    at = qx_json_get(at, key);
    p += length + (p[length] == '.');
  }
  int same = qx_json_string_is(at, want);
  if(same == 0) fprintf(stderr, "%s: %s\n", path, json);
  qx_json_free(value);
  return same;
}

/* a member of a JSON text is true (want 1) or false (want 0) */
static int said_bool(const char* json, const char* key, int want) {
  qx_json* value = qx_json_parse(json, strlen(json), NULL);
  const qx_json* at = qx_json_get(value, key);
  int same = at != NULL && at->type == QX_JSON_BOOL && at->is_true == want;
  if(same == 0) fprintf(stderr, "%s: %s\n", key, json);
  qx_json_free(value);
  return same;
}

static char* view(const char* status, const char* running) {
  return qx_words_update_view(status, strlen(status), running);
}

static void test_update_states(void) {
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

  const char* offer =
    "{\"current\":\"1.2.0\",\"current_build\":40,"
    "\"channel\":\"main\",\"available\":{\"version\":"
    "\"1.3.0\",\"build\":41,\"size\":1250000,\"changelog\":"
    "\"- one\\n\\n- two\\r\\n\"},\"state\":\"idle\","
    "\"progress\":0,\"error\":null}";
  v = view(offer, "");
  CHECK(said(v, "state", "update 1.3.0 available"));
  CHECK(said(v, "notice", "update 1.3.0 available"));
  /* toFixed(1): 1.25 lies between two tenths, JS takes the larger */
  CHECK(said(v, "size", "build 41, 1.3 MB"));
  CHECK(said(v, "install", "Install 1.3.0"));
  CHECK(said_bool(v, "can_install", 1));
  CHECK(said(v, "why.idle", ""));
  CHECK(said(v, "why.busy",
             "a scan is queued or running: install when the "
             "scanner is idle"));
  /* split("\n"), the empty line left out, the \r kept */
  CHECK(v != NULL &&
        strstr(v, "\"changelog\":[\"- one\",\"- two\\u000d\"]") != NULL);
  free(v);
  v = view(offer, "1.3.0");
  CHECK(said(v, "notice",
             "Sancho runs 1.3.0: the page reloads after this "
             "scan"));
  free(v);

  v = view(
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

  v = view(
    "{\"current_build\":40,\"available\":{\"version\":\"1.1.0\","
    "\"build\":39,\"size\":2000000},\"state\":\"idle\"}",
    "");
  CHECK(said(v, "state", "downgrade to 1.1.0 available"));
  CHECK(said(v, "size", "build 39, 2.0 MB"));
  CHECK(said(v, "running", "undefined (build 40)"));
  free(v);

  v = view(
    "{\"available\":{\"version\":\"2\",\"size\":5},\"state\":"
    "\"failed\",\"error\":\"digest\"}",
    "");
  CHECK(said(v, "state", "failed: digest"));
  CHECK(said(v, "why.idle", "Check now, then Install again"));
  CHECK(said(v, "why.busy", "Check now, then Install again"));
  CHECK(said(v, "size", "build undefined, 1 KB"));
  free(v);

  v = view("{\"channel\":\"main\",\"state\":\"checking\"}", "");
  CHECK(said(v, "state", "checking the main channel"));
  CHECK(said(v, "notice", "checking the main channel"));
  free(v);
  v = view("{\"available\":{\"version\":\"3\"},\"state\":\"ready\"}", "");
  CHECK(said(v, "state",
             "3 installed: Sancho restarts once the scanner is "
             "idle"));
  CHECK(said_bool(v, "active", 1));
  free(v);
  /* no size: 0 %; a size of 0 too */
  v = view(
    "{\"available\":{\"version\":\"3\",\"size\":0},\"state\":"
    "\"verifying\",\"progress\":7}",
    "");
  CHECK(said(v, "state", "verifying 3: 0 %"));
  free(v);
}

static void test_microcode_status(void) {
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
  t =
    "{\"scanner\":\"loader\",\"stored\":{\"version\":\"3.06\"},"
    "\"state\":\"failed\",\"error\":\"no answer\"}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 1));
  CHECK(said(s, "step.text",
             "the last upload failed: no answer. Pick the "
             "file again to retry."));
  CHECK(said(s, "failed_retry",
             "the upload failed: no answer. The file is "
             "stored: Try again sends it once more."));
  CHECK(said(s, "version", "3.06"));
  CHECK(said(s, "replace", "Replace"));
  free(s);
  t =
    "{\"scanner\":\"loader\",\"stored\":{\"version\":\"3.06\"},"
    "\"state\":\"idle\"}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 0));
  free(s);
  /* stored missing (not null): not needed, as m.stored === null */
  t = "{\"scanner\":\"loader\",\"state\":\"idle\"}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 0));
  free(s);
  t = "{\"scanner\":\"microcode\",\"state\":\"uploading\"}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said_bool(s, "needed", 1));
  CHECK(said(s, "outcome", "wait"));
  CHECK(said(s, "step.text",
             "uploading the microcode to the "
             "scanner\xe2\x80\xa6"));
  free(s);
  t = "{\"scanner\":\"microcode\",\"state\":\"idle\"}";
  s = qx_words_microcode_status(t, strlen(t));
  CHECK(said(s, "outcome", "runs"));
  free(s);
}

static void test_microcode_sent(void) {
  char* s =
    qx_words_microcode_sent(400, "{\"error\":\"size\",\"size\":12}", 26);
  CHECK(said_bool(s, "accepted", 0));
  CHECK(said(s, "refusal",
             "Sancho refused it: 12 bytes, not 65536. Please "
             "report it."));
  free(s);
  const char* t = "{\"error\":\"unknown\",\"sha256\":\"ab\"}";
  s = qx_words_microcode_sent(422, t, strlen(t));
  CHECK(said(s, "refusal",
             "Sancho refused it: sha256 ab is not on its known "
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
  CHECK(said(s, "refusal", "Sancho: 500 disk"));
  free(s);
  s = qx_words_microcode_sent(502, "{}", 2);
  CHECK(said(s, "refusal", "Sancho: 502"));
  free(s);
  t = "{\"stored\":{\"version\":\"3.06\"},\"uploading\":true}";
  s = qx_words_microcode_sent(202, t, strlen(t));
  CHECK(said_bool(s, "accepted", 1));
  CHECK(said_bool(s, "uploading", 1));
  CHECK(said(s, "refusal", ""));
  CHECK(said(s, "stored", "stored: 3.06"));
  CHECK(said(s, "runs", "the microcode runs: 3.06"));
  free(s);
}

static void test_microcode_picked(void) {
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
  test_update_states();
  test_microcode_status();
  test_microcode_sent();
  test_microcode_picked();
  return TEST_DONE();
}
