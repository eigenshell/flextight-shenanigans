/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_scan_record.h"
#include "test/ftest.h"

#define NEW_ENTRY(n, rest)                                                     \
  "{\"n\":" n                                                                  \
  ",\"number\":null"                                                           \
  ",\"decision\":\"pending\",\"ppi\":null,\"focus_probe\":null,"               \
  "\"fastest\":false,\"hdr\":false,\"name\":\"\","                             \
  "\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,"                        \
  "\"paper\":\"\",\"dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}" \
  ","                                                                          \
  "\"focus\":null,\"raw\":null," rest "}"
#define NOT_FAILED_NO_JPEG "\"failed\":null,\"out\":null,\"earlier\":[]"

static int is_and_free(char* got, const char* want) {
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "got  %s\nwant %s\n", got, want);
  free(got);
  return same;
}

static char* changed_frames(const char* frames, const char* change_text) {
  ft_err error;
  char* text = qx_scan_record_change(frames, strlen(frames), change_text,
                                     strlen(change_text), &error);
  if(text == NULL) fprintf(stderr, "refused: %s\n", error.message);
  return text;
}

static void test_new_record_from_the_landings_choices(void) {
  const char* args =
    "{\"created\":[2026,1,5,9,7,3],\"sancho\":\"0.9\","
    "\"holder\":\"auto\",\"ppi\":1730,\"jpeg\":true,"
    "\"emulsion\":\"portra400\",\"first_frame\":13}";
  ft_err error;
  CHECK(is_and_free(
    qx_scan_record_new(args, strlen(args), "1.2", &error),
    "{\"schema\":14,\"created\":\"2026-01-05T09:07:03\","
    "\"versions\":{\"libft\":\"1.2\",\"sancho\":\"0.9\"},"
    "\"holder\":{\"choice\":\"auto\",\"type\":null,\"code\":null,"
    "\"note\":\"\"},\"ppi\":1730,\"jpeg\":true,\"emulsion\":\"portra400\","
    "\"paper\":\"\",\"proxy\":null,\"detected\":null,\"job\":null,"
    "\"focus\":null,\"first_frame\":13,\"frames\":[]}"));
  CHECK(qx_scan_record_new("{}", 2, "1", &error) == NULL);
}

static void test_new_record_leaves_out_what_is_missing_year_unpadded(void) {
  ft_err error;
  const char* bare = "{\"created\":[999,12,31,23,59,59],\"holder\":\"x\"}";
  char* text = qx_scan_record_new(bare, strlen(bare), "1", &error);
  CHECK(text != NULL &&
        strstr(text, "\"created\":\"999-12-31T23:59:59\"") &&
        strstr(text, "\"versions\":{\"libft\":\"1\"},") &&
        strstr(text, "\"note\":\"\"},\"paper\""));
  free(text);
}

static void test_missing_entry_is_made_in_order_of_number(void) {
  CHECK(is_and_free(
    changed_frames("[" NEW_ENTRY("3", NOT_FAILED_NO_JPEG) "]",
                   "{\"op\":\"failed\",\"n\":1,\"why\":\"gone\"}"),
    "{\"frames\":[" NEW_ENTRY("1",
                              "\"failed\":\"gone\",\"out\":null,\"earlier\":["
                              "]") "," NEW_ENTRY("3", NOT_FAILED_NO_JPEG) "],"
                                                                          "\""
                                                                          "go"
                                                                          "ne"
                                                                          "\""
                                                                          ":["
                                                                          "],"
                                                                          "\""
                                                                          "fi"
                                                                          "lm"
                                                                          "\""
                                                                          ":f"
                                                                          "al"
                                                                          "se"
                                                                          "}"));
}

static void test_entry_without_a_number_sorts_as_equal_to_its_neighbours(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":3},{\"x\":1}]",
                   "{\"op\":\"failed\",\"n\":2,\"why\":\"w\"}"),
    "{\"frames\":[" NEW_ENTRY(
      "2",
      "\"failed\":\"w\",\"out\":null,\"earlier\":[]") ",{\"n\":3},{\"x\":1}],"
                                                      "\"gone\":[],\"film\":"
                                                      "false}"));
}

static void test_sync_defaults_as_js_or_print_once_read_and_film(void) {
  CHECK(is_and_free(
    changed_frames("[]",
                   "{\"op\":\"sync\",\"frames\":[{\"n\":2,"
                   "\"decision\":\"\",\"ppi\":0,\"fastest\":true,"
                   "\"hdr\":true,"
                   "\"dust\":true,\"detail\":{\"nr_sensor\":0,"
                   "\"nr_chroma\":0},"
                   "\"print\":{\"cmyd\":[1,0,0,0],"
                   "\"tone\":[0,9,0,0],\"rotate\":90}}],"
                   "\"film\":{\"emulsion\":\"e\",\"paper\":\"\"}}"),
    "{\"frames\":[{\"n\":2,\"number\":null,\"decision\":\"pending\",\"ppi\":"
    "null,"
    "\"focus_probe\":null,\"fastest\":true,\"hdr\":true,\"name\":\"\","
    "\"cmyd\":[1,0,0,0],\"tone\":[0,9,0,0],"
    "\"rotate\":90,\"paper\":\"\",\"dust\":true,\"detail\":{\"nr_sensor\":0,"
    "\"nr_chroma\":0},\"focus\":null,"
    "\"raw\":null," NOT_FAILED_NO_JPEG
    "}],\"gone\":[],\"film\":true,"
    "\"emulsion\":\"e\",\"paper\":\"\"}"));
}

static void test_a_new_entry_takes_the_paper_new_frames_start_on(void) {
  CHECK(is_and_free(changed_frames("[{\"n\":1,\"paper\":\"p\"}]",
                                   "{\"op\":\"failed\",\"n\":1,\"why\":\"w\","
                                   "\"new_frame_paper\":\"q\"}"),
                    "{\"frames\":[{\"n\":1,\"paper\":\"p\",\"failed\":\"w\"}],"
                    "\"gone\":[],\"film\":false}"));
  char* text = changed_frames("[]",
                              "{\"op\":\"failed\",\"n\":1,\"why\":\"w\","
                              "\"new_frame_paper\":\"q\"}");
  CHECK(text != NULL && strstr(text, "\"paper\":\"q\"") != NULL);
  free(text);
}

static void test_sync_sets_the_paper_of_a_frame_only_when_it_is_named(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":1,\"paper\":\"p\"},{\"n\":2,\"paper\":\"p\"}]",
                   "{\"op\":\"sync\",\"frames\":["
                   "{\"n\":1,\"print\":{\"paper\":\"\"}},"
                   "{\"n\":2,\"print\":{}}]}"),
    "{\"frames\":[{\"n\":1,\"paper\":\"\",\"decision\":\"pending\","
    "\"ppi\":null,\"fastest\":false,\"hdr\":false,\"name\":\"\"},"
    "{\"n\":2,\"paper\":\"p\",\"decision\":\"pending\","
    "\"ppi\":null,\"fastest\":false,\"hdr\":false,\"name\":\"\"}],"
    "\"gone\":[],\"film\":false}"));
}

static void test_prune_keeps_an_entry_that_failed(void) {
  CHECK(is_and_free(
    changed_frames(
      "[" NEW_ENTRY("1", NOT_FAILED_NO_JPEG) "," NEW_ENTRY(
        "2", NOT_FAILED_NO_JPEG) "," NEW_ENTRY("3",
                                               "\"failed\":\"x\",\"out\":null,"
                                               "\"earlier\":[]") "]",
      "{\"op\":\"prune\",\"keep\":[1]}"),
    "{\"frames\":[" NEW_ENTRY("1", NOT_FAILED_NO_JPEG) "," NEW_ENTRY(
      "3", "\"failed\":\"x\",\"out\":null,\"earlier\":[]") "],\"gone\":[],"
                                                           "\"film\":false}"));
}

static void test_prune_keeps_an_entry_with_a_dng_a_jpeg_or_no_failed(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":1,\"raw\":{},\"failed\":null},"
                   "{\"n\":2,\"out\":{},\"failed\":null},{\"n\":3},"
                   "{\"n\":4,\"raw\":null,\"out\":null,\"failed\":null}]",
                   "{\"op\":\"prune\",\"keep\":[]}"),
    "{\"frames\":[{\"n\":1,\"raw\":{},\"failed\":null},"
    "{\"n\":2,\"out\":{},\"failed\":null},{\"n\":3}],"
    "\"gone\":[],\"film\":false}"));
}

static void test_rescanned_dng_names_the_older_one_gone_failed_null(void) {
  char* text = changed_frames(
    "[{\"n\":1,\"raw\":{\"file\":\"raw/01.dng\"},"
    "\"failed\":\"x\"}]",
    "{\"op\":\"raw\",\"n\":1,\"base\":\"01_2\","
    "\"bytes\":5,\"sha256\":\"s\",\"task\":7,\"boot\":0,\"columns\":4,"
    "\"rows\":3}");
  CHECK(is_and_free(text,
                    "{\"frames\":[{\"n\":1,\"raw\":{\"file\":\"raw/01_2.dng\","
                    "\"bytes\":5,\"sha256\":\"s\",\"task\":7,\"boot\":0,"
                    "\"columns\":4,\"rows\":3},"
                    "\"failed\":null}],\"gone\":[\"raw/01.dng\"],"
                    "\"film\":false}"));
}

static void test_new_jpeg_names_the_older_one_and_thumb_gone(void) {
  CHECK(is_and_free(
    changed_frames(
      "[{\"n\":1,\"out\":{\"file\":\"out/01.jpg\","
      "\"thumb\":\"out/thumbs/01.jpg\"}}]",
      "{\"op\":\"out\",\"n\":1,\"out\":{\"file\":\"out/01_2.jpg\"}}"),
    "{\"frames\":[{\"n\":1,\"out\":{\"file\":\"out/01_2.jpg\"}}],"
    "\"gone\":[\"out/01.jpg\",\"out/thumbs/01.jpg\"],\"film\":false}"));
}

static void test_library_render_keeps_the_older_jpeg_as_earlier(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":1,\"out\":{\"file\":\"out/01.jpg\","
                   "\"thumb\":\"out/thumbs/01.jpg\"}}]",
                   "{\"op\":\"out\",\"n\":1,\"keeps_the_older_jpeg\":true,"
                   "\"out\":{\"file\":\"out/01-2.jpg\"}}"),
    "{\"frames\":[{\"n\":1,\"out\":{\"file\":\"out/01-2.jpg\"},"
    "\"earlier\":[\"out/01.jpg\"]}],"
    "\"gone\":[\"out/thumbs/01.jpg\"],\"film\":false}"));
}

static void test_new_jpeg_keeping_its_thumb_name_lists_the_older_once(void) {
  CHECK(is_and_free(
    changed_frames(
      "[{\"n\":1,\"out\":{\"file\":\"out/01-2.jpg\","
      "\"thumb\":\"out/thumbs/01.jpg\"},\"earlier\":[\"out/01.jpg\"]}]",
      "{\"op\":\"out\",\"n\":1,\"keeps_the_older_jpeg\":true,"
      "\"out\":{\"file\":\"out/01-3.jpg\","
      "\"thumb\":\"out/thumbs/01.jpg\"}}"),
    "{\"frames\":[{\"n\":1,\"out\":{\"file\":\"out/01-3.jpg\","
    "\"thumb\":\"out/thumbs/01.jpg\"},"
    "\"earlier\":[\"out/01.jpg\",\"out/01-2.jpg\"]}],"
    "\"gone\":[],\"film\":false}"));
}

static void test_existing_jpeg_change_makes_no_entry(void) {
  CHECK(is_and_free(changed_frames("[]",
                                   "{\"op\":\"out\",\"n\":1,\"out\":{},"
                                   "\"existing\":true}"),
                    "{\"frames\":[],\"gone\":[],\"film\":false}"));
}

static void test_jpeg_record_never_takes_dust_off_that_needs_the_whole_dng(
  void) {
  ft_err error;
  const char* args =
    "{\"base\":\"02\",\"libft\":\"1\",\"emulsion\":\"s\","
    "\"paper\":\"\",\"cmyd\":[0,0,0,0],\"tone\":[9,0,0,-9],\"rotate\":0,"
    "\"detail\":{\"nr_sensor\":1}}";
  CHECK(is_and_free(qx_scan_record_out(args, strlen(args), &error),
                    "{\"file\":\"out/02.jpg\",\"thumb\":\"out/thumbs/02.jpg\","
                    "\"libft\":\"1\",\"emulsion\":\"s\",\"paper\":\"\","
                    "\"cmyd\":[0,0,0,0],\"tone\":[9,0,0,-9],\"rotate\":0,"
                    "\"dust\":false,"
                    "\"detail\":{\"nr_sensor\":1}}"));
}

static void test_focus_record_keeps_the_probes_answer_write_only(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":2,\"focus\":null}]",
                   "{\"op\":\"focus\",\"frames\":[2],\"offset\":-1077,"
                   "\"scale\":4900,\"source\":\"probe\",\"ccd\":0,"
                   "\"lens\":30000,\"expected\":0,\"peak\":-1077.4,"
                   "\"top\":0.12,\"crops\":[[-900,0.12]]}"),
    "{\"frames\":[{\"n\":2,\"focus\":{\"offset\":-1077,\"scale\":4900,"
    "\"source\":\"probe\",\"ccd\":0,\"lens\":30000,\"expected\":0,"
    "\"peak\":-1077.4000000000001,\"top\":0.12,"
    "\"crops\":[[-900,0.12]],\"check\":null}}],\"gone\":[],\"film\":false}"));
}

static void test_a_focus_without_a_probe_has_null_answers_and_no_crops(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":2,\"focus\":null}]",
                   "{\"op\":\"focus\",\"frames\":[2],\"offset\":-3,"
                   "\"scale\":20760,\"source\":\"offset\"}"),
    "{\"frames\":[{\"n\":2,\"focus\":{\"offset\":-3,\"scale\":20760,"
    "\"source\":\"offset\",\"ccd\":null,\"lens\":null,\"expected\":null,"
    "\"peak\":null,\"top\":null,\"crops\":[],\"check\":null}}],"
    "\"gone\":[],\"film\":false}"));
}

static void test_check_goes_onto_a_focus_there_never_a_new_entry(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":2,\"focus\":{\"check\":null}},{\"n\":3,"
                   "\"focus\":null}]",
                   "{\"op\":\"check\",\"frames\":[2,3,4],\"check\":0.965}"),
    "{\"frames\":[{\"n\":2,\"focus\":{\"check\":0.96499999999999997}},"
    "{\"n\":3,\"focus\":null}],\"gone\":[],\"film\":false}"));
}

static void test_unknown_change_or_frames_not_a_list_are_refused(void) {
  CHECK(changed_frames("[]", "{\"op\":\"x\"}") == NULL);
  CHECK(changed_frames("{}", "{\"op\":\"prune\"}") == NULL);
}

static void test_decode_maps_by_number_ledger_failed_and_landed_ascending(
  void) {
  const char* frames =
    "[{\"n\":3,\"decision\":\"confirmed\",\"ppi\":null,\"focus_probe\":0,"
    "\"fastest\":true,\"hdr\":true,"
    "\"dust\":true,\"detail\":{\"b\":1,\"a\":2},\"raw\":{\"file\":\"r\","
    "\"boot\":5,\"task\":9},\"failed\":null},{\"n\":1,\"decision\":"
    "\"skipped\",\"ppi\":3200,\"focus_probe\":null,\"dust\":false,\"detail\":{}"
    ","
    "\"raw\":{\"task\":2},\"failed\":\"x\"},{\"n\":2,\"decision\":"
    "\"pending\",\"ppi\":null,\"focus_probe\":null,\"dust\":false,\"detail\":{}"
    ","
    "\"raw\":{\"task\":4},\"failed\":null}]";
  ft_err error;
  CHECK(is_and_free(
    qx_scan_record_decode(frames, strlen(frames), &error),
    "{\"dec\":{\"3\":\"confirmed\",\"1\":\"skipped\",\"2\":\"pending\"},"
    "\"ppi\":{\"1\":3200},\"fastest\":{\"3\":true},"
    "\"dust\":{\"3\":true,\"1\":false,\"2\":false},"
    "\"detail\":{\"3\":{\"b\":1,\"a\":2},\"1\":{},\"2\":{}},"
    "\"ledger\":[[5,9,3],[null,2,1],[null,4,2]],\"failed\":[1],"
    "\"landed\":[2,3]}"));
}

static void test_decode_detail_that_is_no_object_is_an_empty_object(void) {
  const char* frames =
    "[{\"n\":1,\"decision\":\"pending\",\"detail\":null,\"failed\":null}]";
  ft_err error;
  CHECK(is_and_free(qx_scan_record_decode(frames, strlen(frames), &error),
                    "{\"dec\":{\"1\":\"pending\"},\"ppi\":{},"
                    "\"fastest\":{},\"dust\":{\"1\":false},"
                    "\"detail\":{\"1\":{}},"
                    "\"ledger\":[],"
                    "\"failed\":[],\"landed\":[]}"));
}

static void test_print_read_sets_only_what_is_truthy(void) {
  const char* scan =
    "{\"emulsion\":\"portra400\",\"paper\":\"\",\"frames\":[{\"n\":1,"
    "\"cmyd\":[0,0,0,0],\"rotate\":0,\"name\":\"\"},{\"n\":2,"
    "\"cmyd\":[0,-1,0,0],\"tone\":[0,30,0,-40],\"rotate\":90,\"name\":\"x\","
    "\"paper\":\"\"}]}";
  qx_scan_record_print print;
  ft_err error;
  CHECK(qx_scan_record_print_read(scan, strlen(scan), &print, &error) == 0);
  CHECK(strcmp(print.stock, "portra400") == 0 &&
        print.paper_or_null_for_stock_print == NULL);
  CHECK(print.frame_count == 2);
  CHECK(print.frames[0].frame_number == 1 && print.frames[1].frame_number == 2);
  CHECK(print.frames[0].has_clicks == false &&
        print.frames[0].has_rotate == false &&
        print.frames[0].name == NULL &&
        print.frames[0].paper_or_null_when_missing == NULL);
  CHECK(print.frames[1].has_clicks &&
        print.frames[1].cmyd_clicks[1] == -1 &&
        print.frames[1].tone[1] == 30 &&
        print.frames[1].tone[3] == -40 &&
        print.frames[1].has_rotate &&
        print.frames[1].rotate_degrees == 90 &&
        strcmp(print.frames[1].name, "x") == 0 &&
        strcmp(print.frames[1].paper_or_null_when_missing, "") == 0);
  qx_scan_record_print_free(&print);
  CHECK(qx_scan_record_print_read("{\"frames\":1}", 12, &print, &error) == -1);
}

static void test_print_without_stock_has_an_empty_stock(void) {
  const char* scan = "{\"frames\":[]}";
  qx_scan_record_print print;
  ft_err error;
  CHECK(qx_scan_record_print_read(scan, strlen(scan), &print, &error) == 0);
  CHECK(strcmp(print.stock, "") == 0);
  qx_scan_record_print_free(&print);
}

static void test_print_numbers_are_js_to_int32(void) {
  const char* scan =
    "{\"emulsion\":\"s\",\"frames\":[{\"n\":4294967297,"
    "\"cmyd\":[-2.5,true,\"x\"],\"rotate\":-90.5}]}";
  qx_scan_record_print print;
  ft_err error;
  CHECK(qx_scan_record_print_read(scan, strlen(scan), &print, &error) == 0);
  CHECK(print.frames[0].frame_number == 1);
  CHECK(print.frames[0].cmyd_clicks[0] == -2 &&
        print.frames[0].cmyd_clicks[1] == 1 &&
        print.frames[0].cmyd_clicks[2] == 0 &&
        print.frames[0].cmyd_clicks[3] == 0);
  CHECK(print.frames[0].rotate_degrees == -90);
  qx_scan_record_print_free(&print);
}

static void test_print_name_lone_surrogate_is_u_fffd_as_text_encoder(void) {
  qx_scan_record_print print;
  ft_err error;
  const char* lone =
    "{\"emulsion\":\"s\",\"frames\":[{\"n\":1,\"cmyd\":[],"
    "\"name\":\"a\\ud800\"}]}";
  CHECK(qx_scan_record_print_read(lone, strlen(lone), &print, &error) == 0);
  CHECK(strcmp(print.frames[0].name, "a\xef\xbf\xbd") == 0);
  qx_scan_record_print_free(&print);
}

static void test_only_frames_without_a_number_are_numbered(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":1,\"number\":4},{\"n\":2,\"number\":null}]",
                   "{\"op\":\"number\",\"frames\":[{\"n\":1,\"number\":5},"
                   "{\"n\":2,\"number\":6}]}"),
    "{\"frames\":[{\"n\":1,\"number\":4},{\"n\":2,\"number\":6}],"
    "\"gone\":[],\"film\":false}"));
}

static void test_a_number_another_frame_has_is_refused(void) {
  static const char FRAMES[] =
    "[{\"n\":1,\"number\":4},{\"n\":2,\"number\":null}]";
  static const char CHANGE[] =
    "{\"op\":\"number\",\"frames\":[{\"n\":2,\"number\":4}]}";
  ft_err error = {""};
  CHECK(qx_scan_record_change(FRAMES, strlen(FRAMES), CHANGE, strlen(CHANGE),
                              &error) == NULL);
  CHECK(strcmp(error.message, "scan record: another frame has this number") ==
        0);
}

static void test_a_number_is_given_back_only_without_a_file(void) {
  CHECK(is_and_free(
    changed_frames("[{\"n\":1,\"number\":4,\"raw\":null,\"failed\":\"x\"}]",
                   "{\"op\":\"give_back\",\"n\":1}"),
    "{\"frames\":[{\"n\":1,\"number\":null,\"raw\":null,"
    "\"failed\":\"x\"}],\"gone\":[],\"film\":false}"));
  CHECK(is_and_free(
    changed_frames("[{\"n\":1,\"number\":4,\"raw\":{\"file\":\"raw/04.dng\"}}]",
                   "{\"op\":\"give_back\",\"n\":1}"),
    "{\"frames\":[{\"n\":1,\"number\":4,"
    "\"raw\":{\"file\":\"raw/04.dng\"}}],"
    "\"gone\":[],\"film\":false}"));
}

static void test_prune_keeps_an_entry_with_a_number(void) {
  CHECK(is_and_free(changed_frames("[{\"n\":1,\"number\":4,\"failed\":null},"
                                   "{\"n\":2,\"number\":null,\"failed\":null}]",
                                   "{\"op\":\"prune\",\"keep\":[]}"),
                    "{\"frames\":[{\"n\":1,\"number\":4,\"failed\":null}],"
                    "\"gone\":[],\"film\":false}"));
}

static void test_a_dng_brings_its_number_to_a_frame_that_lost_it(void) {
  char* text = changed_frames("[{\"n\":1,\"number\":null}]",
                              "{\"op\":\"raw\",\"n\":1,\"base\":\"1_06\","
                              "\"number\":6,\"bytes\":5,\"sha256\":\"s\","
                              "\"task\":7,\"boot\":0}");
  CHECK(text != NULL && strstr(text, "{\"n\":1,\"number\":6,") != NULL);
  free(text);
}

int main(void) {
  test_only_frames_without_a_number_are_numbered();
  test_a_number_another_frame_has_is_refused();
  test_a_number_is_given_back_only_without_a_file();
  test_prune_keeps_an_entry_with_a_number();
  test_a_dng_brings_its_number_to_a_frame_that_lost_it();
  test_new_record_from_the_landings_choices();
  test_new_record_leaves_out_what_is_missing_year_unpadded();
  test_missing_entry_is_made_in_order_of_number();
  test_entry_without_a_number_sorts_as_equal_to_its_neighbours();
  test_sync_defaults_as_js_or_print_once_read_and_film();
  test_a_new_entry_takes_the_paper_new_frames_start_on();
  test_sync_sets_the_paper_of_a_frame_only_when_it_is_named();
  test_prune_keeps_an_entry_that_failed();
  test_prune_keeps_an_entry_with_a_dng_a_jpeg_or_no_failed();
  test_rescanned_dng_names_the_older_one_gone_failed_null();
  test_new_jpeg_names_the_older_one_and_thumb_gone();
  test_library_render_keeps_the_older_jpeg_as_earlier();
  test_new_jpeg_keeping_its_thumb_name_lists_the_older_once();
  test_existing_jpeg_change_makes_no_entry();
  test_jpeg_record_never_takes_dust_off_that_needs_the_whole_dng();
  test_focus_record_keeps_the_probes_answer_write_only();
  test_a_focus_without_a_probe_has_null_answers_and_no_crops();
  test_check_goes_onto_a_focus_there_never_a_new_entry();
  test_unknown_change_or_frames_not_a_list_are_refused();
  test_decode_maps_by_number_ledger_failed_and_landed_ascending();
  test_decode_detail_that_is_no_object_is_an_empty_object();
  test_print_read_sets_only_what_is_truthy();
  test_print_without_stock_has_an_empty_stock();
  test_print_numbers_are_js_to_int32();
  test_print_name_lone_surrogate_is_u_fffd_as_text_encoder();
  return TEST_DONE();
}
