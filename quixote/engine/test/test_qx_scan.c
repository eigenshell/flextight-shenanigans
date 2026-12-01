/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_scan: scan.json v4 checked strictly, older schemas brought up, the
 * state of a record as found. The record and the cases are the page
 * test's (tests/fixtures/ftwebd/page_e2e.mjs, library: s1). */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_scan.h"
#include "test/ftest.h"

/* s1: seven frames, 1 and 4-6 with a JPEG, 7 pending */
static const char S1[] =
  "{\"schema\":4,\"created\":\"2026-11-26T10:00:00\",\"versions\":{\"libft\":"
  "\"1"
  ".0.0-alpha1\",\"sancho\":\"1.0.0-alpha1\"},\"holder\":{\"choice\":\"auto\","
  "\"t"
  "ype\":\"24x217\",\"code\":\"0A1F\",\"note\":\"\"},\"ppi\":1730,\"jpeg\":"
  "true,\"sto"
  "ck\":\"portra400\",\"look\":\"\",\"proxy\":\"raw/"
  "strip.dng\",\"detected\":null,"
  "\"job\":null,\"focus\":null,\"frames\":[{\"n\":1,\"decision\":\"confirmed\","
  "\"p"
  "pi\":null,\"peek\":null,\"name\":\"\",\"emulsion\":null,\"cmyd\":[0,0,0,0],"
  "\"r"
  "otate\":0,\"dust\":false,\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0,\"nr_gr"
  "ain\":0,\"sharpen\":0},\"focus\":null,\"raw\":{\"file\":\"raw/"
  "01.dng\",\"bytes"
  "\":10,\"sha256\":\"abababababababababababababababababababababababababa"
  "babababababab\",\"task\":7,\"boot\":1},\"failed\":null,\"out\":{\"file\":"
  "\"out"
  "/01.jpg\",\"thumb\":\"out/thumbs/01.jpg\",\"libft\":\"1.0.0-alpha1\",\"stock"
  "\":\"portra400\",\"look\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":"
  "false,\""
  "detail\":{\"nr_sensor\":1,\"nr_chroma\":2,\"nr_grain\":0,\"sharpen\":0}}},{"
  "\"n\":2,\"decision\":\"confirmed\",\"ppi\":null,\"peek\":null,\"name\":\"\","
  "\"emu"
  "lsion\":null,\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail\":{\"nr"
  "_sensor\":0,\"nr_chroma\":0,\"nr_grain\":0,\"sharpen\":0},\"focus\":null,\"r"
  "aw\":{\"file\":\"raw/02.dng\",\"bytes\":10,\"sha256\":\"abababababababababab"
  "abababababababababababababababababababababab\",\"task\":7,\"boot\":1},\""
  "failed\":null,\"out\":null},{\"n\":3,\"decision\":\"confirmed\",\"ppi\":"
  "null,"
  "\"peek\":null,\"name\":\"\",\"emulsion\":null,\"cmyd\":[0,0,0,0],\"rotate\":"
  "0,"
  "\"dust\":false,\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0,\"nr_grain\":0,"
  "\"s"
  "harpen\":0},\"focus\":null,\"raw\":{\"file\":\"raw/"
  "03.dng\",\"bytes\":10,\"sha"
  "256\":\"abababababababababababababababababababababababababababababab"
  "abab\",\"task\":7,\"boot\":1},\"failed\":null,\"out\":null},{\"n\":4,"
  "\"decisio"
  "n\":\"confirmed\",\"ppi\":null,\"peek\":null,\"name\":\"\",\"emulsion\":"
  "null,\"c"
  "myd\":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail\":{\"nr_sensor\":0,\"nr"
  "_chroma\":0,\"nr_grain\":0,\"sharpen\":0},\"focus\":null,\"raw\":{\"file\":"
  "\"r"
  "aw/04.dng\",\"bytes\":10,\"sha256\":\"ababababababababababababababababab"
  "ababababababababababababababab\",\"task\":7,\"boot\":1},\"failed\":null,\""
  "out\":{\"file\":\"out/04.jpg\",\"thumb\":\"out/thumbs/"
  "04.jpg\",\"libft\":\"1.0"
  ".0-alpha1\",\"stock\":\"portra400\",\"look\":\"\",\"cmyd\":[0,0,0,0],"
  "\"rotate\""
  ":0,\"dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2,\"nr_grain\":0"
  ",\"sharpen\":0}}},{\"n\":5,\"decision\":\"confirmed\",\"ppi\":null,\"peek\":"
  "nu"
  "ll,\"name\":\"\",\"emulsion\":null,\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":"
  "fa"
  "lse,\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0,\"nr_grain\":0,\"sharpen\":0"
  "},\"focus\":null,\"raw\":{\"file\":\"raw/"
  "05.dng\",\"bytes\":10,\"sha256\":\"aba"
  "babababababababababababababababababababababababababababababab\",\"ta"
  "sk\":7,\"boot\":1},\"failed\":null,\"out\":{\"file\":\"out/"
  "05.jpg\",\"thumb\":\""
  "out/thumbs/05.jpg\",\"libft\":\"1.0.0-alpha1\",\"stock\":\"portra400\",\"loo"
  "k\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail\":{\"nr_"
  "senso"
  "r\":1,\"nr_chroma\":2,\"nr_grain\":0,\"sharpen\":0}}},{\"n\":6,\"decision\":"
  "\""
  "confirmed\",\"ppi\":null,\"peek\":null,\"name\":\"\",\"emulsion\":null,"
  "\"cmyd\""
  ":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail\":{\"nr_sensor\":0,\"nr_chr"
  "oma\":0,\"nr_grain\":0,\"sharpen\":0},\"focus\":null,\"raw\":{\"file\":"
  "\"raw/0"
  "6.dng\",\"bytes\":10,\"sha256\":\"ababababababababababababababababababab"
  "ababababababababababababab\",\"task\":7,\"boot\":1},\"failed\":null,\"out\""
  ":{\"file\":\"out/06.jpg\",\"thumb\":\"out/thumbs/"
  "06.jpg\",\"libft\":\"1.0.0-a"
  "lpha1\",\"stock\":\"portra400\",\"look\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":"
  "0,\""
  "dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2,\"nr_grain\":0,\"sh"
  "arpen\":0}}},{\"n\":7,\"decision\":\"pending\",\"ppi\":null,\"peek\":null,"
  "\"na"
  "me\":\"\",\"emulsion\":null,\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"d"
  "etail\":{\"nr_sensor\":0,\"nr_chroma\":0,\"nr_grain\":0,\"sharpen\":0},\"foc"
  "us\":null,\"raw\":null,\"failed\":null,\"out\":null}]}";

/* one change made to s1 (its tree) */
typedef void change_function(qx_json* record);

static qx_json* frame_of(qx_json* record, int index) {
  qx_json* frame = qx_json_get(record, "frames")->first;
  for(int i = 0; i < index; i++) frame = frame->next;
  return frame;
}

static void set_string(qx_json* object, const char* key, const char* text) {
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  CHECK(value != NULL && qx_json_set(object, key, value) == 0);
}

/* s1 changed, as a text (free it) */
static char* changed_text(change_function* change) {
  qx_json* record = qx_json_parse(S1, strlen(S1), NULL);
  CHECK(record != NULL);
  if(change != NULL) change(record);
  char* text = qx_json_to_text(record);
  qx_json_free(record);
  return text;
}

/* what the check says of s1 changed: want */
static int check_says(change_function* change, const char* want) {
  char* text = changed_text(change);
  char* why = qx_scan_check(text, strlen(text));
  int same = why != NULL && strcmp(why, want) == 0;
  if(same == 0) fprintf(stderr, "said \"%s\", want \"%s\"\n", why, want);
  free(why);
  free(text);
  return same;
}

static void no_focus(qx_json* r) { qx_json_remove(frame_of(r, 0), "focus"); }
static void raw_extra(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "raw"), "extra", "1");
}
static void bytes_text(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "raw"), "bytes", "\"10\"");
}
static void file_up(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "raw"), "file", "\"raw/../x.dng\"");
}
static void file_hidden(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "raw"), "file", "\"raw/.x.dng\"");
}
static void sha_short(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "raw"), "sha256", "\"ab\"");
}
static void decision_maybe(qx_json* r) {
  set_string(frame_of(r, 0), "decision", "\"maybe\"");
}
static void rotate_45(qx_json* r) {
  set_string(frame_of(r, 0), "rotate", "45");
}
static void cmyd_three(qx_json* r) {
  set_string(frame_of(r, 0), "cmyd", "[0,0,0]");
}
static void created_space(qx_json* r) {
  set_string(r, "created", "\"2026-11-26 10:00\"");
}
static void code_lower(qx_json* r) {
  set_string(qx_json_get(r, "holder"), "code", "\"0a1f\"");
}
static void code_none(qx_json* r) {
  set_string(qx_json_get(r, "holder"), "code", "\"none\"");
}
static void n_twice(qx_json* r) { set_string(frame_of(r, 1), "n", "1"); }
static void jpeg_yes(qx_json* r) { set_string(r, "jpeg", "\"yes\""); }
static void frames_object(qx_json* r) { set_string(r, "frames", "{}"); }
static void thumb_out(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "out"), "thumb", "\"out/01.jpg\"");
}
static void focus_search(qx_json* r) {
  set_string(frame_of(r, 0), "focus",
             "{\"offset\":-12,\"scale\":1.5,\"source\":\"search\","
             "\"sweep\":[-20,0,20],\"stats\":\"\"}");
}
static void focus_guess(qx_json* r) {
  set_string(frame_of(r, 0), "focus",
             "{\"offset\":0,\"scale\":1,\"source\":\"guess\","
             "\"sweep\":[],\"stats\":\"\"}");
}
static void detail_short(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "out"), "detail", "{\"nr_sensor\":1}");
}
static void ppi_text(qx_json* r) { set_string(r, "ppi", "\"x\""); }
static void index_key(qx_json* r) {
  set_string(r, "rating", "1");
  set_string(r, "7", "1");
  set_string(r, "3", "1");
}
static void sweep_half(qx_json* r) {
  focus_search(r);
  set_string(qx_json_get(frame_of(r, 0), "focus"), "sweep", "[1,2.5]");
}

static void test_check(void) {
  CHECK(check_says(NULL, ""));
  CHECK(check_says(focus_search, ""));
  CHECK(check_says(code_none, ""));
  CHECK(check_says(no_focus, "frames[0].focus is missing"));
  CHECK(check_says(raw_extra, "frames[0].raw.extra is an unknown key"));
  CHECK(
    check_says(bytes_text, "frames[0].raw.bytes is not a whole number from 0"));
  CHECK(check_says(file_up, "frames[0].raw.file is not a file in raw/"));
  CHECK(check_says(file_hidden, "frames[0].raw.file is not a file in raw/"));
  CHECK(check_says(sha_short, "frames[0].raw.sha256 is not 64 hex digits"));
  CHECK(check_says(decision_maybe,
                   "frames[0].decision is not one of \"pending\", "
                   "\"confirmed\", \"skipped\""));
  CHECK(
    check_says(rotate_45, "frames[0].rotate is not one of 0, 90, 180, 270"));
  CHECK(check_says(cmyd_three, "frames[0].cmyd does not hold 4"));
  CHECK(check_says(created_space, "created is not a time YYYY-MM-DDTHH:MM:SS"));
  CHECK(check_says(code_lower,
                   "holder.code is not XXXX (hex), \"none\" or \"unclear\""));
  CHECK(check_says(n_twice, "frame 1 is there twice"));
  CHECK(check_says(jpeg_yes, "jpeg is not true or false"));
  CHECK(check_says(frames_object, "frames is not a list"));
  CHECK(
    check_says(thumb_out, "frames[0].out.thumb is not a file in out/thumbs/"));
  CHECK(check_says(focus_guess,
                   "frames[0].focus.source is not one of \"offset\", "
                   "\"check\", \"sweep\", \"search\""));
  CHECK(check_says(detail_short, "frames[0].out.detail.nr_chroma is missing"));
  CHECK(check_says(ppi_text, "ppi is not a number"));
  /* Object.keys order: the index keys first, the smallest first */
  CHECK(check_says(index_key, "3 is an unknown key"));
  CHECK(
    check_says(sweep_half, "frames[0].focus.sweep[1] is not a whole number"));
  char* why = qx_scan_check("[1]", 3);
  CHECK(why != NULL && strcmp(why, "it is not an object") == 0);
  free(why);
  why = qx_scan_check("{", 1);
  CHECK(why != NULL && strncmp(why, "it is not JSON (", 16) == 0);
  free(why);
}

/* the state of text: {"state","why","scan"} read back */
static qx_json* state_of(const char* text) {
  char* state = qx_scan_state(text, strlen(text));
  CHECK(state != NULL);
  qx_json* value = qx_json_parse(state, strlen(state), NULL);
  CHECK(value != NULL);
  free(state);
  return value;
}

static int state_says(const char* text, const char* state, const char* why) {
  qx_json* value = state_of(text);
  int same = qx_json_string_is(qx_json_get(value, "state"), state) &&
             qx_json_string_is(qx_json_get(value, "why"), why);
  if(same == 0) {
    fprintf(stderr, "said %s: %s\n", qx_json_get(value, "state")->string,
            qx_json_get(value, "why")->string);
  }
  qx_json_free(value);
  return same;
}

static void test_state(void) {
  CHECK(state_says("{", "broken",
                   "scan.json is not JSON (unexpected end of the text at "
                   "byte 1)"));
  CHECK(state_says("[]", "broken", "scan.json is not a JSON object"));
  CHECK(state_says("{}", "broken",
                   "scan.json has no schema (a whole number "
                   "from 1)"));
  CHECK(state_says("{\"schema\":1.5}", "broken",
                   "scan.json has no schema (a whole number from 1)"));
  CHECK(state_says("{\"schema\":0}", "broken",
                   "scan.json has no schema (a whole number from 1)"));
  CHECK(state_says("{\"schema\":5}", "read-only",
                   "made by a newer version of this page (scan schema 5, "
                   "this page knows 4)"));
  CHECK(state_says("{\"schema\":1e21}", "read-only",
                   "made by a newer version of this page (scan schema "
                   "1e+21, this page knows 4)"));
  CHECK(state_says("{\"schema\":4,\"rating\":1}", "broken",
                   "scan.json rating is an unknown key"));
  /* ok: the record itself, as read */
  qx_json* value = state_of(S1);
  CHECK(qx_json_string_is(qx_json_get(value, "state"), "ok"));
  char* scan = qx_json_to_text(qx_json_get(value, "scan"));
  char* s1 = changed_text(NULL);
  CHECK(strcmp(scan, s1) == 0);
  free(scan);
  free(s1);
  qx_json_free(value);
}

/* s1 as v2: no dust anywhere (main's v2) */
static void as_v2(qx_json* r) {
  set_string(r, "schema", "2");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    qx_json_remove(f, "dust");
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out)) qx_json_remove(out, "dust");
  }
}
/* the dust page's own v2: focus_checked where focus is, frame 1's dust
 * on (its JPEG's off) */
static void as_dust_v2(qx_json* r) {
  as_v2(r);
  qx_json_remove(r, "focus");
  set_string(r, "focus_checked", "true");
  set_string(frame_of(r, 0), "dust", "true");
  set_string(qx_json_get(frame_of(r, 0), "out"), "dust", "false");
}
/* a v3: no JPEG holds its noise reduction */
static void as_v3(qx_json* r) {
  set_string(r, "schema", "3");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out)) qx_json_remove(out, "detail");
  }
}
/* a v1: v2 with focus_checked in place of focus */
static void as_v1(qx_json* r) {
  as_dust_v2(r);
  set_string(r, "schema", "1");
}

/* s1 changed, read: ok; its {"state","why","scan"} (free it) */
static qx_json* read_ok(change_function* change) {
  char* text = changed_text(change);
  char* state = qx_scan_state(text, strlen(text));
  free(text);
  CHECK(state != NULL);
  qx_json* value = qx_json_parse(state, strlen(state), NULL);
  free(state);
  CHECK(qx_json_string_is(qx_json_get(value, "state"), "ok"));
  return value;
}

/* frames[i].dust and frames[i].out.dust (2: no out) */
static void check_dust(const qx_json* scan, int frame_1_dust) {
  int index = 0;
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL;
      f = f->next, index++) {
    qx_json* dust = qx_json_get(f, "dust");
    CHECK(dust->type == QX_JSON_BOOL &&
          dust->is_true == (index == 0 && frame_1_dust));
    qx_json* out = qx_json_get(f, "out");
    bool has_out = index == 0 || (index >= 3 && index <= 5);
    CHECK(has_out ? qx_json_get(out, "dust")->is_true == false
                  : out->type == QX_JSON_NULL);
  }
}

static void test_bring_up(void) {
  qx_json* value = read_ok(as_v2);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == 4);
  CHECK(qx_json_get(scan, "focus")->type == QX_JSON_NULL);
  check_dust(scan, 0);
  qx_json_free(value);

  value = read_ok(as_dust_v2);
  scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "focus_checked") == NULL);
  CHECK(qx_json_get(scan, "focus")->type == QX_JSON_NULL);
  /* focus came back last: JS adds a missing key at the end */
  CHECK(qx_json_get(scan, "focus")->next == NULL);
  check_dust(scan, 1);
  qx_json_free(value);

  value = read_ok(as_v1);
  scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == 4);
  check_dust(scan, 1);
  qx_json_free(value);

  /* v3: each JPEG's noise reduction its frame's (here all 0) */
  value = read_ok(as_v3);
  scan = qx_json_get(value, "scan");
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL; f = f->next) {
    qx_json* out = qx_json_get(f, "out");
    if(out->type == QX_JSON_NULL) continue;
    char* detail = qx_json_to_text(qx_json_get(out, "detail"));
    CHECK(strcmp(detail,
                 "{\"nr_sensor\":0,\"nr_chroma\":0,\"nr_grain\":0,"
                 "\"sharpen\":0}") == 0);
    free(detail);
  }
  qx_json_free(value);

  /* a v3 frame without a detail of its own: its JPEG's is null, and the
   * check says so */
  CHECK(state_says("{\"schema\":3,\"frames\":[{\"out\":{}}]}", "broken",
                   "scan.json created is missing"));
}

int main(void) {
  test_check();
  test_state();
  test_bring_up();
  return TEST_DONE();
}
