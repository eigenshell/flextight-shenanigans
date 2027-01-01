/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_scan.h"
#include "test/ftest.h"

static const char SEVEN_FRAMES_1_AND_4_TO_6_WITH_A_JPEG_7_PENDING[] =
  "{\"schema\":14,\"created\":\"2026-11-26T10:00:00\",\"versions\":{\"libft\""
  ":\"1.0.0-alpha1\",\"sancho\":\"1.0.0-alpha1\"},\"holder\":{\"choice\":\"au"
  "to\",\"type\":\"24x217\",\"code\":\"0A1F\",\"note\":\"\"},\"ppi\":1730,\"j"
  "peg\":true,\"emulsion\":\"portra400\",\"paper\":\"\",\"proxy\":\"raw/strip"
  ".dng\",\"detected\":null,\"job\":null,\"focus\":null,\"first_frame\":1,"
  "\"frames\":[{\"n\":1,"
  "\"number\":1,\"decision\":\"confirmed\",\"ppi\":null,\"focus_probe\":null,"
  "\"fastest\":false,\"hdr\":false,\"name\":\"\",\"cmyd\":[0,0,0,0],\"tone\":"
  "[0,0,0,0],\"rotate\":0,\"paper\":\"\",\"dust\":false,\"detail\":{\"nr_sens"
  "or\":0,\"nr_chroma\":0},\"focus\":null,\"raw\":{\"file\":\"raw/01.dng\",\""
  "bytes\":10,\"sha256\":\"ababababababababababababababababababababababababab"
  "ababababababab\",\"task\":7,\"boot\":1,\"columns\":null,\"rows\":null},\"f"
  "ailed\":null,\"out\":{\"file\":\"out/01.jpg\",\"thumb\":\"out/thumbs/01.jp"
  "g\",\"libft\":\"1.0.0-alpha1\",\"emulsion\":\"portra400\",\"paper\":\"\","
  "\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail"
  "\":{\"nr_sensor\":1,\"nr_chroma\":2}},\"earlier\":[]},{\"n\":2,\"number\":"
  "2,\"decision\":\"confirmed\",\"ppi\":null,\"focus_probe\":null,\"fastest\""
  ":false,\"hdr\":false,\"name\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],"
  "\"rotate\":0,\"paper\":\"\",\"dust\":false,\"detail\":{\"nr_sensor\":0,\"n"
  "r_chroma\":0},\"focus\":null,\"raw\":{\"file\":\"raw/02.dng\",\"bytes\":10"
  ",\"sha256\":\"abababababababababababababababababababababababababababababab"
  "abab\",\"task\":7,\"boot\":1,\"columns\":null,\"rows\":null},\"failed\":nu"
  "ll,\"out\":null,\"earlier\":[]},{\"n\":3,\"number\":3,\"decision\":\"confi"
  "rmed\",\"ppi\":null,\"focus_probe\":null,\"fastest\":false,\"hdr\":false,"
  "\"name\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"paper\""
  ":\"\",\"dust\":false,\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},\"focus"
  "\":null,\"raw\":{\"file\":\"raw/03.dng\",\"bytes\":10,\"sha256\":\"abababa"
  "babababababababababababababababababababababababababababab\",\"task\":7,\"b"
  "oot\":1,\"columns\":null,\"rows\":null},\"failed\":null,\"out\":null,\"ear"
  "lier\":[]},{\"n\":4,\"number\":4,\"decision\":\"confirmed\",\"ppi\":null,"
  "\"focus_probe\":null,\"fastest\":false,\"hdr\":false,\"name\":\"\",\"cmyd"
  "\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"paper\":\"\",\"dust\":false"
  ",\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},\"focus\":null,\"raw\":{\"fi"
  "le\":\"raw/04.dng\",\"bytes\":10,\"sha256\":\"abababababababababababababab"
  "abababababababababababababababababab\",\"task\":7,\"boot\":1,\"columns\":n"
  "ull,\"rows\":null},\"failed\":null,\"out\":{\"file\":\"out/04.jpg\",\"thum"
  "b\":\"out/thumbs/04.jpg\",\"libft\":\"1.0.0-alpha1\",\"emulsion\":\"portra"
  "400\",\"paper\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\""
  "dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}},\"earlier\":[]}"
  ",{\"n\":5,\"number\":5,\"decision\":\"confirmed\",\"ppi\":null,\"focus_pro"
  "be\":null,\"fastest\":false,\"hdr\":false,\"name\":\"\",\"cmyd\":[0,0,0,0]"
  ",\"tone\":[0,0,0,0],\"rotate\":0,\"paper\":\"\",\"dust\":false,\"detail\":"
  "{\"nr_sensor\":0,\"nr_chroma\":0},\"focus\":null,\"raw\":{\"file\":\"raw/0"
  "5.dng\",\"bytes\":10,\"sha256\":\"abababababababababababababababababababab"
  "abababababababababababab\",\"task\":7,\"boot\":1,\"columns\":null,\"rows\""
  ":null},\"failed\":null,\"out\":{\"file\":\"out/05.jpg\",\"thumb\":\"out/th"
  "umbs/05.jpg\",\"libft\":\"1.0.0-alpha1\",\"emulsion\":\"portra400\",\"pape"
  "r\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"dust\":false"
  ",\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}},\"earlier\":[]},{\"n\":6,\""
  "number\":6,\"decision\":\"confirmed\",\"ppi\":null,\"focus_probe\":null,\""
  "fastest\":false,\"hdr\":false,\"name\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[0"
  ",0,0,0],\"rotate\":0,\"paper\":\"\",\"dust\":false,\"detail\":{\"nr_sensor"
  "\":0,\"nr_chroma\":0},\"focus\":null,\"raw\":{\"file\":\"raw/06.dng\",\"by"
  "tes\":10,\"sha256\":\"abababababababababababababababababababababababababab"
  "abababababab\",\"task\":7,\"boot\":1,\"columns\":null,\"rows\":null},\"fai"
  "led\":null,\"out\":{\"file\":\"out/06.jpg\",\"thumb\":\"out/thumbs/06.jpg"
  "\",\"libft\":\"1.0.0-alpha1\",\"emulsion\":\"portra400\",\"paper\":\"\",\""
  "cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail\""
  ":{\"nr_sensor\":1,\"nr_chroma\":2}},\"earlier\":[]},{\"n\":7,\"number\":7,"
  "\"decision\":\"pending\",\"ppi\":null,\"focus_probe\":null,\"fastest\":fal"
  "se,\"hdr\":false,\"name\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rot"
  "ate\":0,\"paper\":\"\",\"dust\":false,\"detail\":{\"nr_sensor\":0,\"nr_chr"
  "oma\":0},\"focus\":null,\"raw\":null,\"failed\":null,\"out\":null,\"earlie"
  "r\":[]}]}";

typedef void record_change_function(qx_json* record);

static qx_json* frame_of(qx_json* record, int index) {
  qx_json* frame = qx_json_get(record, "frames")->first;
  for(int i = 0; i < index; i++) frame = frame->next;
  return frame;
}

static void set_string(qx_json* object, const char* key, const char* text) {
  qx_json* value = qx_json_parse(text, strlen(text), NULL);
  CHECK(value != NULL && qx_json_set(object, key, value) == 0);
}

static char* seven_frames_changed_text(record_change_function* change) {
  qx_json* record = qx_json_parse(
    SEVEN_FRAMES_1_AND_4_TO_6_WITH_A_JPEG_7_PENDING,
    strlen(SEVEN_FRAMES_1_AND_4_TO_6_WITH_A_JPEG_7_PENDING), NULL);
  CHECK(record != NULL);
  if(change != NULL) change(record);
  char* text = qx_json_to_text(record);
  qx_json_free(record);
  return text;
}

static int check_says(record_change_function* change, const char* want) {
  char* text = seven_frames_changed_text(change);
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
static void tone_three(qx_json* r) {
  set_string(frame_of(r, 0), "tone", "[0,0,0]");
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
static void number_twice(qx_json* r) {
  set_string(frame_of(r, 1), "number", "1");
}
static void number_0(qx_json* r) { set_string(frame_of(r, 1), "number", "0"); }
static void no_number(qx_json* r) { qx_json_remove(frame_of(r, 1), "number"); }
static void jpeg_yes(qx_json* r) { set_string(r, "jpeg", "\"yes\""); }
static void frames_object(qx_json* r) { set_string(r, "frames", "{}"); }
static void thumb_out(qx_json* r) {
  set_string(qx_json_get(frame_of(r, 0), "out"), "thumb", "\"out/01.jpg\"");
}
static void focus_probe(qx_json* r) {
  set_string(frame_of(r, 0), "focus",
             "{\"offset\":-1077,\"scale\":4900,\"source\":\"probe\","
             "\"ccd\":12000,\"lens\":30000,\"expected\":-900,"
             "\"peak\":-1077.4,\"top\":0.1201,"
             "\"crops\":[[-2700,0.073],[-900,0.1194],[900,0.0573]],"
             "\"check\":0.965}");
}
static void focus_guess(qx_json* r) {
  focus_probe(r);
  set_string(qx_json_get(frame_of(r, 0), "focus"), "source", "\"search\"");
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
static void crop_half(qx_json* r) {
  focus_probe(r);
  set_string(qx_json_get(frame_of(r, 0), "focus"), "crops",
             "[[1,0.1],[2.5,0.2]]");
}
static void rotate_minus_0(qx_json* r) {
  set_string(frame_of(r, 0), "rotate", "-0");
}
static void raw_extra_and_no_bytes(qx_json* r) {
  raw_extra(r);
  qx_json_remove(qx_json_get(frame_of(r, 0), "raw"), "bytes");
}

static void test_check_says_each_unfit_value_by_its_path(void) {
  CHECK(check_says(NULL, ""));
  CHECK(check_says(focus_probe, ""));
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
  CHECK(check_says(tone_three, "frames[0].tone does not hold 4"));
  CHECK(check_says(created_space, "created is not a time YYYY-MM-DDTHH:MM:SS"));
  CHECK(check_says(code_lower,
                   "holder.code is not XXXX (hex), \"none\" or \"unclear\""));
  CHECK(check_says(n_twice, "frame 1 is there twice"));
  CHECK(check_says(number_twice, "two frames have the number 1"));
  CHECK(check_says(number_0, "frames[1].number is not a whole number from 1"));
  CHECK(check_says(no_number, "frames[1].number is missing"));
  CHECK(check_says(jpeg_yes, "jpeg is not true or false"));
  CHECK(check_says(frames_object, "frames is not a list"));
  CHECK(
    check_says(thumb_out, "frames[0].out.thumb is not a file in out/thumbs/"));
  CHECK(check_says(focus_guess,
                   "frames[0].focus.source is not one of \"offset\", "
                   "\"probe\""));
  CHECK(check_says(detail_short, "frames[0].out.detail.nr_chroma is missing"));
  CHECK(check_says(ppi_text, "ppi is not a number"));
  CHECK(
    check_says(crop_half, "frames[0].focus.crops[1] is not [offset, score]"));
}

static void test_unknown_index_keys_are_said_first_smallest_first(void) {
  CHECK(check_says(index_key, "3 is an unknown key"));
}

static void test_unknown_key_is_said_before_a_missing_key(void) {
  CHECK(check_says(raw_extra_and_no_bytes,
                   "frames[0].raw.extra is an unknown key"));
}

static void test_turn_minus_0_is_turn_0_as_js_includes_takes_it(void) {
  CHECK(check_says(rotate_minus_0, ""));
}

static void test_check_of_a_list_or_of_no_json(void) {
  char* why = qx_scan_check("[1]", 3);
  CHECK(why != NULL && strcmp(why, "it is not an object") == 0);
  free(why);
  why = qx_scan_check("{", 1);
  CHECK(why != NULL && strncmp(why, "it is not JSON (", 16) == 0);
  free(why);
}

static qx_json* parsed_state_of(const char* text) {
  char* state = qx_scan_state(text, strlen(text));
  CHECK(state != NULL);
  qx_json* value = qx_json_parse(state, strlen(state), NULL);
  CHECK(value != NULL);
  free(state);
  return value;
}

static int state_says(const char* text, const char* state, const char* why) {
  qx_json* value = parsed_state_of(text);
  int same = qx_json_string_is(qx_json_get(value, "state"), state) &&
             qx_json_string_is(qx_json_get(value, "why"), why);
  if(same == 0) {
    fprintf(stderr, "said %s: %s\n", qx_json_get(value, "state")->string,
            qx_json_get(value, "why")->string);
  }
  qx_json_free(value);
  return same;
}

static void test_broken_or_read_only_state_says_why(void) {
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
  CHECK(state_says("{\"schema\":15}", "read-only",
                   "made by a newer version of this page (scan schema 15, "
                   "this page knows 14)"));
  CHECK(state_says("{\"schema\":1e21}", "read-only",
                   "made by a newer version of this page (scan schema "
                   "1e+21, this page knows 14)"));
  CHECK(state_says("{\"schema\":5,\"rating\":1}", "broken",
                   "scan.json rating is an unknown key"));
}

static void test_ok_state_holds_the_record_as_read(void) {
  qx_json* value =
    parsed_state_of(SEVEN_FRAMES_1_AND_4_TO_6_WITH_A_JPEG_7_PENDING);
  CHECK(qx_json_string_is(qx_json_get(value, "state"), "ok"));
  char* scan = qx_json_to_text(qx_json_get(value, "scan"));
  char* unchanged = seven_frames_changed_text(NULL);
  CHECK(strcmp(scan, unchanged) == 0);
  free(scan);
  free(unchanged);
  qx_json_free(value);
}

static void rename_key(qx_json* object, const char* from, const char* to) {
  qx_json* value = qx_json_get(object, from);
  CHECK(value != NULL && qx_json_set(object, to, qx_json_new_copy(value)) == 0);
  qx_json_remove(object, from);
}
static void add_v8_detail_keys_always_0(qx_json* detail) {
  set_string(detail, "nr_grain", "0");
  set_string(detail, "sharpen", "0");
}
static void remove_the_papers_of_the_frames(qx_json* r) {
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next)
    qx_json_remove(f, "paper");
}
static void as_v12_without_numbers(qx_json* r) {
  set_string(r, "schema", "12");
  qx_json_remove(r, "first_frame");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next)
    qx_json_remove(f, "number");
}
static void as_v13_with_a_number_for_every_frame(qx_json* r) {
  set_string(r, "schema", "13");
  set_string(r, "detected",
             "\"holder = x\\n[frame 14]\\nx = 1\\n[frame 13]\\n\"");
  qx_json_remove(r, "first_frame");
  set_string(frame_of(r, 1), "raw", "null");
  set_string(frame_of(r, 1), "failed", "\"full\"");
  set_string(frame_of(r, 2), "raw", "null");
  set_string(frame_of(r, 2), "earlier", "[\"out/03.jpg\"]");
}
static void as_v11_with_one_paper_for_the_strip(qx_json* r) {
  as_v12_without_numbers(r);
  remove_the_papers_of_the_frames(r);
  set_string(r, "schema", "11");
  set_string(r, "emulsion", "\"kodak-gold-200\"");
  set_string(r, "paper", "\"kodak-royal\"");
}
static void with_two_papers(qx_json* r) {
  set_string(r, "paper", "\"kodak-royal\"");
  set_string(frame_of(r, 1), "paper", "\"kodak-endura\"");
}
static void as_v10_with_clicks(qx_json* r) {
  as_v12_without_numbers(r);
  remove_the_papers_of_the_frames(r);
  set_string(r, "schema", "10");
  set_string(frame_of(r, 0), "cmyd", "[-1,0,99,-99]");
  set_string(qx_json_get(frame_of(r, 0), "out"), "cmyd", "[1,-2,0,10]");
}
static void as_v9_without_tone(qx_json* r) {
  as_v12_without_numbers(r);
  remove_the_papers_of_the_frames(r);
  set_string(r, "schema", "9");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    qx_json_remove(f, "tone");
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out)) qx_json_remove(out, "tone");
  }
}
static void as_v8_with_stock_look_and_keys_always_null_or_0(qx_json* r) {
  as_v9_without_tone(r);
  set_string(r, "schema", "8");
  rename_key(r, "emulsion", "stock");
  rename_key(r, "paper", "look");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    set_string(f, "emulsion", "null");
    add_v8_detail_keys_always_0(qx_json_get(f, "detail"));
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out) == false) continue;
    rename_key(out, "emulsion", "stock");
    rename_key(out, "paper", "look");
    add_v8_detail_keys_always_0(qx_json_get(out, "detail"));
  }
}
static void as_v2_without_dust(qx_json* r) {
  as_v8_with_stock_look_and_keys_always_null_or_0(r);
  set_string(r, "schema", "2");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    qx_json_remove(f, "dust");
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out)) qx_json_remove(out, "dust");
  }
}
static void as_dust_page_v2_with_focus_checked_and_frame_1_dust(qx_json* r) {
  as_v2_without_dust(r);
  qx_json_remove(r, "focus");
  set_string(r, "focus_checked", "true");
  set_string(frame_of(r, 0), "dust", "true");
  set_string(qx_json_get(frame_of(r, 0), "out"), "dust", "false");
}
static void as_v3_without_jpeg_detail(qx_json* r) {
  as_v8_with_stock_look_and_keys_always_null_or_0(r);
  set_string(r, "schema", "3");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out)) qx_json_remove(out, "detail");
  }
}
static void as_v7_with_peek_and_a_sweep(qx_json* r) {
  as_v8_with_stock_look_and_keys_always_null_or_0(r);
  set_string(r, "schema", "7");
  set_string(r, "job",
             "\"[strip]\\nholder = 24x217\\n[frame 1]\\npeek = yes   # a focus "
             "peek\\nppi = 1730\\n\"");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    set_string(
      f, "peek",
      qx_json_get(f, "focus_probe")->type == QX_JSON_NULL ? "null" : "1");
    qx_json_remove(f, "focus_probe");
  }
  set_string(frame_of(r, 0), "peek", "1");
  set_string(frame_of(r, 0), "focus",
             "{\"offset\":-1077,\"scale\":4900,\"source\":\"search\","
             "\"sweep\":[-2700,-900,900],"
             "\"stats\":\"sharp=-2700:0.0730,-900:0.1194,900:0.0573\"}");
  set_string(frame_of(r, 1), "focus",
             "{\"offset\":-5,\"scale\":4900,\"source\":\"offset\","
             "\"sweep\":[],\"stats\":\"\"}");
}
static void as_v7_with_an_infinite_probe_offset(qx_json* r) {
  as_v7_with_peek_and_a_sweep(r);
  set_string(frame_of(r, 0), "focus",
             "{\"offset\":-1077,\"scale\":4900,\"source\":\"search\","
             "\"sweep\":[-2700,-900,900],"
             "\"stats\":\"sharp=-2700:0.0730,Infinity:0.1194,900:0.0573\"}");
}
static void as_v6_without_hdr(qx_json* r) {
  as_v7_with_peek_and_a_sweep(r);
  set_string(r, "schema", "6");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next)
    qx_json_remove(f, "hdr");
}
static void as_v5_without_fastest(qx_json* r) {
  as_v6_without_hdr(r);
  set_string(r, "schema", "5");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next)
    qx_json_remove(f, "fastest");
}
static void as_v4_without_earlier_or_raw_pixels(qx_json* r) {
  as_v5_without_fastest(r);
  set_string(r, "schema", "4");
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next) {
    qx_json_remove(f, "earlier");
    qx_json* raw = qx_json_get(f, "raw");
    if(qx_json_is_object(raw)) {
      qx_json_remove(raw, "columns");
      qx_json_remove(raw, "rows");
    }
  }
}
static void as_v1_with_focus_checked_and_frame_1_dust(qx_json* r) {
  as_dust_page_v2_with_focus_checked_and_frame_1_dust(r);
  set_string(r, "schema", "1");
}

static void as_v8_with_a_leftover_peek(qx_json* r) {
  set_string(frame_of(r, 0), "peek", "1");
}

static void with_a_leftover_stock(qx_json* r) {
  set_string(r, "stock", "\"portra400\"");
}

static qx_json* read_changed_expecting_ok(record_change_function* change) {
  char* text = seven_frames_changed_text(change);
  char* state = qx_scan_state(text, strlen(text));
  free(text);
  CHECK(state != NULL);
  qx_json* value = qx_json_parse(state, strlen(state), NULL);
  free(state);
  CHECK(qx_json_string_is(qx_json_get(value, "state"), "ok"));
  return value;
}

static void check_jpegs_dust_off_frames_too_but_frame_1(
  const qx_json* scan, bool is_frame_1_dust_on) {
  int index = 0;
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL;
      f = f->next, index++) {
    qx_json* dust = qx_json_get(f, "dust");
    CHECK(dust->type == QX_JSON_BOOL &&
          dust->is_true == (index == 0 && is_frame_1_dust_on));
    qx_json* out = qx_json_get(f, "out");
    bool has_out = index == 0 || (index >= 3 && index <= 5);
    CHECK(has_out ? qx_json_get(out, "dust")->is_true == false
                  : out->type == QX_JSON_NULL);
  }
}

static void test_v2_is_brought_up_with_dust_off(void) {
  qx_json* value = read_changed_expecting_ok(as_v2_without_dust);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  CHECK(qx_json_get(scan, "focus")->type == QX_JSON_NULL);
  check_jpegs_dust_off_frames_too_but_frame_1(scan, false);
  qx_json_free(value);
}

static void test_dust_page_v2_drops_focus_checked_adds_new_fields_last_as_js(
  void) {
  qx_json* value = read_changed_expecting_ok(
    as_dust_page_v2_with_focus_checked_and_frame_1_dust);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "focus_checked") == NULL);
  CHECK(qx_json_get(scan, "focus")->type == QX_JSON_NULL);
  const qx_json* first_frame = qx_json_get(scan, "focus")->next;
  CHECK(strcmp(first_frame->key, "first_frame") == 0);
  CHECK(first_frame->next == NULL);
  check_jpegs_dust_off_frames_too_but_frame_1(scan, true);
  qx_json_free(value);
}

static void test_v1_is_brought_up_to_5_keeping_its_dust(void) {
  qx_json* value =
    read_changed_expecting_ok(as_v1_with_focus_checked_and_frame_1_dust);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  check_jpegs_dust_off_frames_too_but_frame_1(scan, true);
  qx_json_free(value);
}

static void test_v3_jpeg_takes_its_frames_noise_reduction(void) {
  qx_json* value = read_changed_expecting_ok(as_v3_without_jpeg_detail);
  qx_json* scan = qx_json_get(value, "scan");
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL; f = f->next) {
    qx_json* out = qx_json_get(f, "out");
    if(out->type == QX_JSON_NULL) continue;
    char* detail = qx_json_to_text(qx_json_get(out, "detail"));
    CHECK(strcmp(detail, "{\"nr_sensor\":0,\"nr_chroma\":0}") == 0);
    free(detail);
  }
  qx_json_free(value);
}

static void test_v5_frames_get_planned_for_dmax(void) {
  qx_json* value = read_changed_expecting_ok(as_v5_without_fastest);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL; f = f->next) {
    qx_json* fastest = qx_json_get(f, "fastest");
    CHECK(fastest != NULL &&
          fastest->type == QX_JSON_BOOL &&
          fastest->is_true == false);
  }
  qx_json_free(value);
}

static void test_v6_frames_get_hdr_off(void) {
  qx_json* value = read_changed_expecting_ok(as_v6_without_hdr);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL; f = f->next) {
    qx_json* hdr = qx_json_get(f, "hdr");
    CHECK(hdr != NULL && hdr->type == QX_JSON_BOOL && hdr->is_true == false);
  }
  qx_json_free(value);
}

static void test_v4_frames_get_no_earlier_jpegs_and_unknown_raw_pixels(void) {
  qx_json* value =
    read_changed_expecting_ok(as_v4_without_earlier_or_raw_pixels);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL; f = f->next) {
    qx_json* earlier = qx_json_get(f, "earlier");
    CHECK(earlier->type == QX_JSON_ARRAY && earlier->count == 0);
    qx_json* raw = qx_json_get(f, "raw");
    if(qx_json_is_object(raw))
      CHECK(qx_json_get(raw, "columns")->type == QX_JSON_NULL &&
            qx_json_get(raw, "rows")->type == QX_JSON_NULL);
  }
  qx_json_free(value);
}

static void test_v7_peek_and_sweep_are_read_as_focus_probe_and_crops(void) {
  qx_json* value = read_changed_expecting_ok(as_v7_with_peek_and_a_sweep);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  const qx_json* job = qx_json_get(scan, "job");
  CHECK(strstr(job->string, "\nfocus_probe = yes   # a focus peek\n") != NULL);
  CHECK(strstr(job->string, "\npeek = ") == NULL);
  qx_json* first = frame_of(scan, 0);
  CHECK(qx_json_get(first, "peek") == NULL);
  CHECK(qx_json_get(first, "focus_probe")->number == 1);
  CHECK(qx_json_get(frame_of(scan, 2), "focus_probe")->type == QX_JSON_NULL);
  qx_json* focus = qx_json_get(first, "focus");
  CHECK(qx_json_string_is(qx_json_get(focus, "source"), "probe"));
  CHECK(qx_json_get(focus, "sweep") == NULL &&
        qx_json_get(focus, "stats") == NULL);
  const qx_json* crops = qx_json_get(focus, "crops");
  CHECK(crops->count == 3);
  CHECK(crops->first->first->number == -2700 &&
        crops->first->first->next->number == 0.0730);
  CHECK(crops->last->first->number == 900 &&
        crops->last->first->next->number == 0.0573);
  CHECK(qx_json_get(focus, "check")->type == QX_JSON_NULL &&
        qx_json_get(focus, "peak")->type == QX_JSON_NULL);
  qx_json* second = qx_json_get(frame_of(scan, 1), "focus");
  CHECK(qx_json_string_is(qx_json_get(second, "source"), "offset"));
  CHECK(qx_json_get(second, "crops")->count == 0);
  qx_json_free(value);
}

static void test_v7_crops_stop_at_an_offset_that_is_not_a_number(void) {
  qx_json* value =
    read_changed_expecting_ok(as_v7_with_an_infinite_probe_offset);
  qx_json* focus =
    qx_json_get(frame_of(qx_json_get(value, "scan"), 0), "focus");
  const qx_json* crops = qx_json_get(focus, "crops");
  CHECK(crops->count == 1);
  CHECK(crops->first->first->number == -2700);
  qx_json_free(value);
}

static void test_v8_refuses_the_v7_peek_key(void) {
  CHECK(
    check_says(as_v8_with_a_leftover_peek, "frames[0].peek is an unknown key"));
}

static void test_v10_refuses_the_v8_stock_key(void) {
  CHECK(check_says(with_a_leftover_stock, "stock is an unknown key"));
}

static void check_tone_is_0(const qx_json* tone) {
  CHECK(tone != NULL && tone->type == QX_JSON_ARRAY && tone->count == 4);
  for(const qx_json* slider = tone->first; slider != NULL;
      slider = slider->next)
    CHECK(slider->type == QX_JSON_NUMBER && slider->number == 0);
}

static void check_detail_is_sensor_and_chroma_only(const qx_json* detail) {
  CHECK(detail->count == 2 &&
        qx_json_get(detail, "nr_sensor") != NULL &&
        qx_json_get(detail, "nr_chroma") != NULL);
}

static void test_v8_stock_and_look_are_read_as_emulsion_and_paper(void) {
  qx_json* value =
    read_changed_expecting_ok(as_v8_with_stock_look_and_keys_always_null_or_0);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  CHECK(qx_json_string_is(qx_json_get(scan, "emulsion"), "portra400"));
  CHECK(qx_json_string_is(qx_json_get(scan, "paper"), ""));
  CHECK(qx_json_get(scan, "stock") == NULL &&
        qx_json_get(scan, "look") == NULL);
  for(qx_json* f = qx_json_get(scan, "frames")->first; f != NULL; f = f->next) {
    CHECK(qx_json_get(f, "emulsion") == NULL);
    check_detail_is_sensor_and_chroma_only(qx_json_get(f, "detail"));
    qx_json* out = qx_json_get(f, "out");
    if(out->type == QX_JSON_NULL) continue;
    CHECK(qx_json_string_is(qx_json_get(out, "emulsion"), "portra400"));
    CHECK(qx_json_string_is(qx_json_get(out, "paper"), ""));
    CHECK(qx_json_get(out, "stock") == NULL &&
          qx_json_get(out, "look") == NULL);
    check_detail_is_sensor_and_chroma_only(qx_json_get(out, "detail"));
  }
  qx_json_free(value);
}

static void with_no_number_for_frame_7(qx_json* r) {
  set_string(frame_of(r, 6), "number", "null");
}

static void test_v9_frames_and_jpegs_get_tone_sliders_at_0(void) {
  qx_json* value = read_changed_expecting_ok(as_v9_without_tone);
  char* scan = qx_json_to_text(qx_json_get(value, "scan"));
  char* same_scan_now = seven_frames_changed_text(with_no_number_for_frame_7);
  qx_json* got = qx_json_parse(scan, strlen(scan), NULL);
  CHECK(qx_json_get(got, "schema")->number == QX_SCAN_SCHEMA);
  for(qx_json* f = qx_json_get(got, "frames")->first; f != NULL; f = f->next) {
    check_tone_is_0(qx_json_get(f, "tone"));
    qx_json* out = qx_json_get(f, "out");
    if(qx_json_is_object(out)) check_tone_is_0(qx_json_get(out, "tone"));
  }
  CHECK(strlen(scan) == strlen(same_scan_now));
  free(scan);
  free(same_scan_now);
  qx_json_free(got);
  qx_json_free(value);
}

static bool holds_numbers(const qx_json* list, const double want[4]) {
  const qx_json* item = list->first;
  for(int i = 0; i < 4; i++, item = item->next)
    if(item == NULL || item->number != want[i]) return false;
  return item == NULL;
}

static void test_v10_clicks_of_frames_and_jpegs_become_thirds(void) {
  qx_json* value = read_changed_expecting_ok(as_v10_with_clicks);
  qx_json* scan = qx_json_get(value, "scan");
  qx_json* frame = frame_of(scan, 0);
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  CHECK(holds_numbers(qx_json_get(frame, "cmyd"),
                      (const double[4]){-3, 0, 297, -297}));
  CHECK(holds_numbers(qx_json_get(qx_json_get(frame, "out"), "cmyd"),
                      (const double[4]){3, -6, 0, 30}));
  qx_json_free(value);
}

static void test_v11_clicks_stay_as_they_are(void) {
  char* text = seven_frames_changed_text(as_v10_with_clicks);
  char* once = qx_scan_state(text, strlen(text));
  qx_json* first = qx_json_parse(once, strlen(once), NULL);
  char* scan = qx_json_to_text(qx_json_get(first, "scan"));
  char* twice = qx_scan_state(scan, strlen(scan));
  CHECK(strcmp(once, twice) == 0);
  free(text);
  free(once);
  free(scan);
  free(twice);
  qx_json_free(first);
}

static void test_v11_paper_of_the_strip_becomes_the_paper_of_every_frame(void) {
  qx_json* value =
    read_changed_expecting_ok(as_v11_with_one_paper_for_the_strip);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  CHECK(qx_json_string_is(qx_json_get(scan, "paper"), "kodak-royal"));
  for(int i = 0; i < 7; i++)
    CHECK(qx_json_string_is(qx_json_get(frame_of(scan, i), "paper"),
                            "kodak-royal"));
  qx_json* out = qx_json_get(frame_of(scan, 0), "out");
  CHECK(qx_json_string_is(qx_json_get(out, "paper"), ""));
  qx_json_free(value);
}

static bool is_null(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_NULL;
}

static void test_v13_frames_never_scanned_lose_their_number(void) {
  qx_json* value =
    read_changed_expecting_ok(as_v13_with_a_number_for_every_frame);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  CHECK(qx_json_get(scan, "first_frame")->number == 13);
  for(int i = 0; i < 6; i++)
    CHECK(qx_json_get(frame_of(scan, i), "number")->number == i + 1);
  CHECK(is_null(qx_json_get(frame_of(scan, 6), "number")));
  qx_json_free(value);
}

static void without_any_number(qx_json* r) {
  for(qx_json* f = qx_json_get(r, "frames")->first; f != NULL; f = f->next)
    set_string(f, "number", "null");
}

static void test_many_frames_may_have_no_number(void) {
  CHECK(check_says(without_any_number, ""));
}

static void test_v12_frames_get_the_number_their_files_have(void) {
  qx_json* value = read_changed_expecting_ok(as_v12_without_numbers);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_get(scan, "schema")->number == QX_SCAN_SCHEMA);
  for(int i = 0; i < 6; i++)
    CHECK(qx_json_get(frame_of(scan, i), "number")->number == i + 1);
  CHECK(is_null(qx_json_get(frame_of(scan, 6), "number")));
  CHECK(qx_json_get(scan, "first_frame")->number == 1);
  CHECK(qx_json_string_is(
    qx_json_get(qx_json_get(frame_of(scan, 3), "raw"), "file"), "raw/04.dng"));
  qx_json_free(value);
  CHECK(state_says("{\"schema\":12,\"frames\":[{}]}", "broken",
                   "scan.json created is missing"));
}

static void test_v12_frames_keep_two_papers(void) {
  qx_json* value = read_changed_expecting_ok(with_two_papers);
  qx_json* scan = qx_json_get(value, "scan");
  CHECK(qx_json_string_is(qx_json_get(frame_of(scan, 0), "paper"), ""));
  CHECK(
    qx_json_string_is(qx_json_get(frame_of(scan, 1), "paper"), "kodak-endura"));
  qx_json_free(value);
  CHECK(
    check_says(remove_the_papers_of_the_frames, "frames[0].paper is missing"));
}

static void test_v3_frame_without_detail_is_brought_up_then_checked(void) {
  CHECK(state_says("{\"schema\":3,\"frames\":[{\"out\":{}}]}", "broken",
                   "scan.json created is missing"));
}

int main(void) {
  test_check_says_each_unfit_value_by_its_path();
  test_unknown_index_keys_are_said_first_smallest_first();
  test_unknown_key_is_said_before_a_missing_key();
  test_turn_minus_0_is_turn_0_as_js_includes_takes_it();
  test_check_of_a_list_or_of_no_json();
  test_broken_or_read_only_state_says_why();
  test_ok_state_holds_the_record_as_read();
  test_v2_is_brought_up_with_dust_off();
  test_dust_page_v2_drops_focus_checked_adds_new_fields_last_as_js();
  test_v1_is_brought_up_to_5_keeping_its_dust();
  test_v7_peek_and_sweep_are_read_as_focus_probe_and_crops();
  test_v7_crops_stop_at_an_offset_that_is_not_a_number();
  test_v8_refuses_the_v7_peek_key();
  test_v10_refuses_the_v8_stock_key();
  test_v8_stock_and_look_are_read_as_emulsion_and_paper();
  test_v9_frames_and_jpegs_get_tone_sliders_at_0();
  test_v3_jpeg_takes_its_frames_noise_reduction();
  test_v10_clicks_of_frames_and_jpegs_become_thirds();
  test_v11_clicks_stay_as_they_are();
  test_v11_paper_of_the_strip_becomes_the_paper_of_every_frame();
  test_v12_frames_get_the_number_their_files_have();
  test_v13_frames_never_scanned_lose_their_number();
  test_many_frames_may_have_no_number();
  test_v12_frames_keep_two_papers();
  test_v3_frame_without_detail_is_brought_up_then_checked();
  test_v5_frames_get_planned_for_dmax();
  test_v6_frames_get_hdr_off();
  test_v4_frames_get_no_earlier_jpegs_and_unknown_raw_pixels();
  return TEST_DONE();
}
