/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>

#include "qx_library_rules.h"
#include "test/ftest.h"

static int call_gives_exactly(const char* call, const char* input,
                              const char* want) {
  ft_err error;
  char* got = qx_library_rules(call, input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(!same) fprintf(stderr, "%s gave %s\n", call, got ? got : error.message);
  free(got);
  return same;
}

static int call_is_refused_with(const char* call, const char* input,
                                const char* why) {
  ft_err error;
  char* got = qx_library_rules(call, input, strlen(input), &error);
  int refused = got == NULL && strncmp(error.message, why, strlen(why)) == 0;
  if(!refused) fprintf(stderr, "%s gave %s\n", call, got ? got : "-");
  free(got);
  return refused;
}

static void test_listed_skips_chromes_staged_writes(void) {
  CHECK(call_gives_exactly(
    "listed", "{\"names\":[\"a.jpg\",\"a.jpg.crswap\",\".crswap\",\"scans\"]}",
    "{\"names\":[\"a.jpg\",\"scans\"]}"));
  CHECK(call_gives_exactly("listed", "{}", "{\"names\":[]}"));
}

static void test_missing_is_broken_with_no_scan_json(void) {
  CHECK(call_gives_exactly(
    "missing", "{}",
    "{\"state\":\"broken\",\"why\":\"no scan.json\",\"scan\":null}"));
}

static void test_sizes_are_the_band_rows_and_the_look_side(void) {
  CHECK(call_gives_exactly("sizes", "{}",
                           "{\"render_band_rows\":64,\"look_band_rows\":256,"
                           "\"look_long_side_px\":2048}"));
}

static void test_out_copies_the_scans_print_of_the_frame(void) {
  CHECK(call_gives_exactly(
    "out",
    "{\"scan\":{\"emulsion\":\"e\",\"paper\":\"start\",\"frames\":["
    "{\"n\":2,\"paper\":\"own\",\"cmyd\":[1,2,3,4],\"tone\":[5,6,7,8],"
    "\"rotate\":90,"
    "\"dust\":true,"
    "\"detail\":{\"nr_sensor\":0}}]},"
    "\"n\":2,\"file\":\"out/a.jpg\",\"thumb\":\"out/thumbs/a.jpg\","
    "\"libft\":\"1.0\"}",
    "{\"file\":\"out/a.jpg\",\"thumb\":\"out/thumbs/a.jpg\",\"libft\":\"1.0\","
    "\"emulsion\":\"e\",\"paper\":\"own\",\"cmyd\":[1,2,3,4],\"tone\":[5,6,7,8]"
    ","
    "\"rotate\":90,\"dust\":true,\"detail\":{\"nr_sensor\":0}}"));
  CHECK(call_gives_exactly(
    "out",
    "{\"scan\":{\"frames\":[{\"n\":1}]},\"n\":1,\"file\":\"f\","
    "\"thumb\":\"t\",\"libft\":\"v\"}",
    "{\"file\":\"f\",\"thumb\":\"t\",\"libft\":\"v\",\"detail\":{}}"));
  CHECK(call_is_refused_with("out", "{\"scan\":{\"frames\":[]},\"n\":1}",
                             "out: the frame is not in scan.json"));
}

static void test_record_refuses_a_broken_scan_or_a_gone_frame(void) {
  CHECK(call_gives_exactly(
    "record",
    "{\"read\":{\"state\":\"broken\",\"why\":\"no scan.json\",\"scan\":null},"
    "\"n\":1,\"out\":{\"file\":\"out/a.jpg\"}}",
    "{\"why\":\"scan.json broken: no scan.json: out/a.jpg not recorded\","
    "\"scan\":null,\"change\":null}"));
  CHECK(call_gives_exactly(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":2}]}},"
    "\"n\":1,\"out\":{\"file\":\"out/a.jpg\"}}",
    "{\"why\":\"the frame is no longer in scan.json: out/a.jpg not recorded\","
    "\"scan\":null,\"change\":null}"));
}

static void test_record_keeps_the_earlier_jpeg_and_fills_the_raw_size(void) {
  CHECK(call_gives_exactly(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"file\":\"raw/a.dng\",\"columns\":null},"
    "\"out\":{\"file\":\"out/old.jpg\"},\"earlier\":[]}]}},"
    "\"n\":1,\"out\":{\"file\":\"out/a.jpg\"},"
    "\"raw\":{\"columns\":30,\"rows\":20},\"review_holds\":false}",
    "{\"why\":\"\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"file\":\"raw/a.dng\",\"columns\":30,\"rows\":20},"
    "\"out\":{\"file\":\"out/a.jpg\"},\"earlier\":[\"out/old.jpg\"]}]},"
    "\"change\":null}"));
  CHECK(call_gives_exactly(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"columns\":5,\"rows\":6},"
    "\"out\":{\"file\":\"out/a.jpg\"},\"earlier\":[\"out/x.jpg\"]}]}},"
    "\"n\":1,\"out\":{\"file\":\"out/a.jpg\"},"
    "\"raw\":{\"columns\":30,\"rows\":20},\"review_holds\":false}",
    "{\"why\":\"\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"columns\":5,\"rows\":6},"
    "\"out\":{\"file\":\"out/a.jpg\"},\"earlier\":[\"out/x.jpg\"]}]},"
    "\"change\":null}"));
}

static void test_record_gives_the_review_its_change_when_it_holds(void) {
  CHECK(call_gives_exactly(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"columns\":null}}]}},"
    "\"n\":1,\"out\":{\"file\":\"out/a.jpg\"},"
    "\"raw\":{\"columns\":30,\"rows\":20},\"review_holds\":true}",
    "{\"why\":\"\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"columns\":null},\"out\":{\"file\":\"out/a.jpg\"}}]},"
    "\"change\":{\"op\":\"out\",\"n\":1,\"out\":{\"file\":\"out/a.jpg\"},"
    "\"existing\":true,\"keeps_the_older_jpeg\":true}}"));
}

static void test_record_without_an_out_object_or_raw_size_is_safe(void) {
  CHECK(call_is_refused_with(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1}]}},"
    "\"n\":1,\"review_holds\":false}",
    "record: out is not an object"));
  CHECK(call_is_refused_with(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1}]}},"
    "\"n\":1,\"out\":\"out/a.jpg\",\"review_holds\":false}",
    "record: out is not an object"));
  CHECK(call_gives_exactly(
    "record",
    "{\"read\":{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"file\":\"raw/a.dng\",\"columns\":null}}]}},"
    "\"n\":1,\"out\":{\"file\":\"out/a.jpg\"},\"review_holds\":false}",
    "{\"why\":\"\",\"scan\":{\"frames\":[{\"n\":1,"
    "\"raw\":{\"file\":\"raw/a.dng\",\"columns\":null,\"rows\":null},"
    "\"out\":{\"file\":\"out/a.jpg\"}}]},\"change\":null}"));
}

static void test_turn_is_the_canvas_transform_of_each_orientation(void) {
  static const char* const WANT[] = {
    "{\"transform\":[1,0,0,1,0,0]}",   "{\"transform\":[1,0,0,1,0,0]}",
    "{\"transform\":[-1,0,0,1,30,0]}", "{\"transform\":[-1,0,0,-1,30,20]}",
    "{\"transform\":[1,0,0,-1,0,20]}", "{\"transform\":[0,1,1,0,0,0]}",
    "{\"transform\":[0,1,-1,0,20,0]}", "{\"transform\":[0,-1,-1,0,20,30]}",
    "{\"transform\":[0,-1,1,0,0,30]}", "{\"transform\":[1,0,0,1,0,0]}",
  };
  for(int orientation = 0; orientation <= 9; orientation++) {
    char input[96];
    snprintf(input, sizeof input,
             "{\"orientation\":%d,\"width\":30,\"height\":20}", orientation);
    CHECK(call_gives_exactly("turn", input, WANT[orientation]));
  }
  CHECK(call_gives_exactly("turn", "{\"width\":30,\"height\":20}", WANT[1]));
}

static void test_place_reads_old_and_new_ids(void) {
  CHECK(call_gives_exactly(
    "place", "{\"id\":\"2026-12-24_001\"}",
    "{\"id\":\"2026-12-24_001\",\"folder\":\"2026-12-24_001\","
    "\"record\":\"scan.json\",\"preview\":1,\"prefix\":\"\","
    "\"preview_file\":\"preview.dng\"}"));
  CHECK(call_gives_exactly(
    "place", "{\"id\":\"2026-12-24_001.preview2\"}",
    "{\"id\":\"2026-12-24_001.preview2\",\"folder\":\"2026-12-24_001\","
    "\"record\":\"preview2.json\",\"preview\":2,\"prefix\":\"2_\","
    "\"preview_file\":\"preview2.dng\"}"));
  CHECK(call_gives_exactly(
    "place", "{\"id\":\"My film.preview2\",\"is_folder\":true}",
    "{\"id\":\"My film.preview2\",\"folder\":\"My film.preview2\","
    "\"record\":\"scan.json\",\"preview\":1,\"prefix\":\"\","
    "\"preview_file\":\"preview.dng\"}"));
}

static void test_leave_undecides_only_confirmed_frames_without_a_raw(void) {
  CHECK(call_gives_exactly(
    "leave",
    "{\"scan\":{\"schema\":9,\"frames\":["
    "{\"n\":1,\"decision\":\"confirmed\",\"raw\":{\"file\":\"raw/01.dng\"}},"
    "{\"n\":2,\"decision\":\"confirmed\",\"raw\":null,\"failed\":\"stopped\"},"
    "{\"n\":3,\"decision\":\"skipped\",\"raw\":null},"
    "{\"n\":4,\"decision\":\"pending\",\"raw\":null}]}}",
    "{\"scan\":{\"schema\":9,\"frames\":["
    "{\"n\":1,\"decision\":\"confirmed\",\"raw\":{\"file\":\"raw/01.dng\"}},"
    "{\"n\":2,\"decision\":\"pending\",\"raw\":null,\"failed\":\"stopped\"},"
    "{\"n\":3,\"decision\":\"skipped\",\"raw\":null},"
    "{\"n\":4,\"decision\":\"pending\",\"raw\":null}]},\"changed\":true}"));
  CHECK(call_gives_exactly(
    "leave", "{\"scan\":{\"frames\":[{\"n\":1,\"decision\":\"pending\"}]}}",
    "{\"scan\":{\"frames\":[{\"n\":1,\"decision\":\"pending\"}]},"
    "\"changed\":false}"));
  CHECK(call_is_refused_with("leave", "{}", "leave: scan is not an object"));
}

static void test_an_unknown_call_or_bad_json_is_refused(void) {
  CHECK(call_is_refused_with("nothing", "{}", "no library rule nothing"));
  CHECK(call_is_refused_with("listed", "{", ""));
}

int main(void) {
  test_listed_skips_chromes_staged_writes();
  test_missing_is_broken_with_no_scan_json();
  test_sizes_are_the_band_rows_and_the_look_side();
  test_out_copies_the_scans_print_of_the_frame();
  test_record_refuses_a_broken_scan_or_a_gone_frame();
  test_record_keeps_the_earlier_jpeg_and_fills_the_raw_size();
  test_record_gives_the_review_its_change_when_it_holds();
  test_record_without_an_out_object_or_raw_size_is_safe();
  test_turn_is_the_canvas_transform_of_each_orientation();
  test_place_reads_old_and_new_ids();
  test_leave_undecides_only_confirmed_frames_without_a_raw();
  test_an_unknown_call_or_bad_json_is_refused();
  return TEST_DONE();
}
