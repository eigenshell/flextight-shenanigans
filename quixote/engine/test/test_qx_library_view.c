/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_library_view.h"
#include "test/ftest.h"

static int view_gives_exactly(char* (*view)(const char*, size_t, ft_err*),
                              const char* input, const char* want) {
  ft_err error;
  char* got = view(input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "said %s\nwant %s\n", got, want);
  free(got);
  return same;
}

static int view_output_contains(char* (*view)(const char*, size_t, ft_err*),
                                const char* input, const char* part) {
  ft_err error;
  char* got = view(input, strlen(input), &error);
  int has = got != NULL && strstr(got, part) != NULL;
  if(has == 0) fprintf(stderr, "said %s\nwithout %s\n", got, part);
  free(got);
  return has;
}

static void test_words_open_library(void) {
  CHECK(view_gives_exactly(
    qx_library_view_words,
    "{\"api\":true,\"dir\":\"lib\",\"perm\":\"granted\","
    "\"state\":\"library\",\"why\":\"\",\"said\":\"\","
    "\"said_bad\":false}",
    "{\"card\":{\"path\":\"lib\",\"path_none\":false,"
    "\"pick_hidden\":false,\"pick_label\":\"Choose another"
    "\xe2\x80\xa6\",\"make_hidden\":true,\"allow_hidden\":true,"
    "\"text\":\"library open: read and write allowed\","
    "\"bad\":false},\"viewer\":{\"words\":null,"
    "\"allow\":false}}"));
}

static void test_words_without_folder_api_hide_the_picker_and_say_so_twice(
  void) {
  CHECK(view_output_contains(qx_library_view_words,
                             "{\"api\":false,\"dir\":null}",
                             "\"pick_hidden\":true"));
  CHECK(view_output_contains(
    qx_library_view_words, "{\"api\":false,\"dir\":null}",
    "\"words\":{\"text\":\"" QX_LIBRARY_VIEW_NO_API "\",\"bad\":true}"));
}

static void test_words_asked_again_offer_allow_access_then_the_last_click(
  void) {
  CHECK(view_output_contains(
    qx_library_view_words,
    "{\"api\":true,\"dir\":\"lib\",\"perm\":\"prompt\","
    "\"state\":\"\",\"why\":\"\",\"said\":\"choosing "
    "cancelled: nothing changed\",\"said_bad\":false}",
    "\"allow_hidden\":false,\"text\":\"remembered: the browser "
    "asks once more after a restart: Allow access (Chrome: "
    "\xe2\x80\x9c"
    "Allow on every visit\xe2\x80\x9d keeps it allowed) "
    "\xc2\xb7 choosing cancelled: nothing changed\","
    "\"bad\":false}"));
  CHECK(view_output_contains(
    qx_library_view_words, "{\"api\":true,\"dir\":\"lib\",\"perm\":\"prompt\"}",
    "\"allow\":true}"));
}

static void test_words_not_a_library_offer_create_library_here(void) {
  CHECK(view_output_contains(
    qx_library_view_words,
    "{\"api\":true,\"dir\":\"e\",\"perm\":\"granted\","
    "\"state\":\"not-a-library\",\"why\":\"no library.json in "
    "this folder\",\"said\":\"\",\"said_bad\":false}",
    "\"make_hidden\":false"));
  CHECK(view_output_contains(
    qx_library_view_words,
    "{\"api\":true,\"dir\":\"e\",\"perm\":\"granted\","
    "\"state\":\"not-a-library\",\"why\":\"x\"}",
    "\"words\":{\"text\":\"e is not a library (x): card C makes "
    "one\",\"bad\":true}"));
}

static void test_words_unknown_state_leave_card_c_blank(void) {
  CHECK(
    view_output_contains(qx_library_view_words,
                         "{\"api\":true,\"dir\":\"e\",\"perm\":\"granted\","
                         "\"state\":\"odd\",\"why\":\"\"}",
                         "\"text\":\"\",\"bad\":false},\"viewer\":{\"words\":{"
                         "\"text\":\"e: not opened\",\"bad\":true}"));
}

static void test_words_refuse_input_that_is_not_json(void) {
  ft_err error;
  CHECK(qx_library_view_words("{", 1, &error) == NULL);
}

static const char SCAN[] =
  "{\"created\":\"2026-11-26T10:00:00\",\"stock\":\"generic-neg\","
  "\"look\":\"\",\"ppi\":1730.5,\"proxy\":\"raw/strip.dng\",\"frames\":["
  "{\"n\":1,\"name\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
  "\"raw\":{\"file\":\"raw/01.dng\",\"bytes\":100,\"columns\":4000,"
  "\"rows\":3000},"
  "\"out\":{\"file\":\"out/01.jpg\",\"thumb\":\"out/thumbs/01.jpg\","
  "\"libft\":\"1.0\",\"stock\":\"generic-neg\",\"look\":\"\","
  "\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}},"
  "\"earlier\":[\"out/01-2.jpg\"]},"
  "{\"n\":2,\"name\":\"b\",\"cmyd\":[1,0,0,0],\"rotate\":90,\"dust\":true,"
  "\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},"
  "\"raw\":{\"file\":\"raw/02_2.dng\",\"bytes\":7},\"out\":null},"
  "{\"n\":3,\"name\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},\"raw\":null,"
  "\"out\":null}]}";

static void test_look_sorts_unknown_by_utf16_units_surrogate_pair_first(void) {
  char input[4096];
  snprintf(input, sizeof input,
           "{\"scan\":%s,\"files\":[[\"scan.json\",null],"
           "[\"raw/01.dng\",100],[\"out/01.jpg\",null],"
           "[\"out/01-2.jpg\",null],"
           "[\"out/thumbs/01.jpg\",null],[\"raw/02_2.dng\",8],"
           "[\"z\",null],[\"\xef\xbd\x81\",null],[\"\xf0\x9f\x98\x80\",null],"
           "[\"B\",null]]}",
           SCAN);
  CHECK(view_gives_exactly(
    qx_library_view_look, input,
    "{\"proxy\":\"missing\",\"frames\":["
    "{\"n\":1,\"raw\":\"ok\",\"out\":\"rendered\"},"
    "{\"n\":2,\"raw\":\"size changed\",\"out\":\"not rendered\"},"
    "{\"n\":3,\"raw\":\"none\",\"out\":\"not rendered\"}],"
    "\"unknown\":[\"B\",\"z\",\"\xf0\x9f\x98\x80\","
    "\"\xef\xbd\x81\"]}"));
}

static void tiles_input_of_libft(char* input, size_t capacity,
                                 const char* proxy, bool read_only,
                                 const char* libft) {
  snprintf(input, capacity,
           "{\"look\":{\"id\":\"x\",\"state\":\"ok\",\"why\":\"\","
           "\"scan\":%s,\"proxy\":\"%s\",\"frames\":["
           "{\"n\":1,\"raw\":\"ok\",\"out\":\"rendered\"},"
           "{\"n\":2,\"raw\":\"size changed\",\"out\":\"not rendered\"},"
           "{\"n\":3,\"raw\":\"none\",\"out\":\"not rendered\"}],"
           "\"unknown\":[\"a\",\"b\"]},\"read_only\":%s,"
           "\"writable\":true,\"libft\":\"%s\"}",
           SCAN, proxy, read_only ? "true" : "false", libft);
}

static void tiles_input(char* input, size_t capacity, const char* proxy,
                        bool read_only) {
  tiles_input_of_libft(input, capacity, proxy, read_only, "1.1");
}

static void test_tiles_say_each_scanned_frames_ppi_and_pixels(void) {
  char input[4096];
  tiles_input(input, sizeof input, "ok", false);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"size\":\"1730.5 ppi \xc2\xb7 4000 \xc3\x97 "
                             "3000 px (12.0 MP)\""));
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"text\":\"raw changed\",\"size\":\"1730.5 "
                             "ppi\""));
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"text\":\"not scanned\",\"size\":\"\""));
}

static void test_tiles_offer_no_render_when_rendered_with_todays_libft(void) {
  char input[4096];
  tiles_input_of_libft(input, sizeof input, "ok", false, "1.0");
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"text\":\"rendered\",\"size\":\"1730.5 ppi "
                             "\xc2\xb7 4000 \xc3\x97 3000 px (12.0 MP)\","
                             "\"render\":\"\",\"edit\":true"));
}

static void test_tiles_note_names_when_film_paper_and_missing_balance(void) {
  char input[4096];
  tiles_input(input, sizeof input, "missing", false);
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "\"note\":\"2026-11-26 10:00:00 \xc2\xb7 Generic colour "
    "negative \xc2\xb7 the stock's own print "
    "\xc2\xb7 raw/strip.dng (the strip's balance) is missing: "
    "no frame can be rendered\""));
}

static void test_tiles_without_strip_balance_offer_no_render_or_edit(void) {
  char input[4096];
  tiles_input(input, sizeof input, "missing", false);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "{\"n\":1,\"label\":\"01\",\"state\":\"rendered\","
                             "\"text\":\"rendered with libft 1.0 (today 1.1)\","
                             "\"size\":\"1730.5 ppi \xc2\xb7 4000 \xc3\x97 "
                             "3000 px (12.0 MP)\","
                             "\"render\":\"\",\"edit\":false,"
                             "\"thumb\":\"out/thumbs/01.jpg\"}"));
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "{\"n\":2,\"label\":\"02 b\",\"state\":\"raw changed\""));
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "\"unknown\":\"files this scan does not name (left as they "
    "are, never used): a, b\""));
}

static void test_tiles_with_strip_balance_offer_render_and_edit(void) {
  char input[4096];
  tiles_input(input, sizeof input, "ok", false);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"render\":\"Update look\",\"edit\":true"));
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "{\"n\":3,\"label\":\"03\",\"state\":\"not scanned\","
    "\"text\":\"not scanned\",\"size\":\"\",\"render\":\"\","
    "\"edit\":false"));
}

static void test_tiles_of_a_read_only_library_offer_no_render_or_edit(void) {
  char input[4096];
  tiles_input(input, sizeof input, "ok", true);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "{\"n\":1,\"label\":\"01\",\"state\":"
                             "\"rendered\",\"text\":\"rendered with libft "
                             "1.0 (today 1.1)\",\"size\":"));
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "px (12.0 MP)\",\"render\":\"\","
                             "\"edit\":false"));
}

static void test_tiles_of_a_broken_scan_are_none(void) {
  CHECK(view_gives_exactly(
    qx_library_view_tiles,
    "{\"look\":{\"state\":\"broken\",\"why\":\"no scan.json\"}}",
    "{\"note\":\"broken: no scan.json: shown as it is, never "
    "written over\",\"bad\":true,\"tiles\":null,"
    "\"unknown\":\"\"}"));
}

static void test_frame(void) {
  char input[4096];
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":2,"
           "\"size\":null}",
           SCAN);
  CHECK(view_gives_exactly(
    qx_library_view_frame, input,
    "{\"why\":\"\",\"raw\":\"raw/02_2.dng\",\"bytes\":7,"
    "\"proxy\":\"raw/strip.dng\",\"jpg_path\":\"out/02_2.jpg\","
    "\"thumb_path\":\"out/thumbs/02_2.jpg\",\"jpg_name\":\"02_2.jpg\","
    "\"thumb_name\":\"02_2.jpg\"}"));
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":2,"
           "\"size\":9}",
           SCAN);
  CHECK(view_gives_exactly(
    qx_library_view_frame, input,
    "{\"why\":\"raw/02_2.dng is 9 bytes, scan.json recorded 7: "
    "it changed since the scan\"}"));
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":3}",
           SCAN);
  CHECK(view_gives_exactly(qx_library_view_frame, input,
                           "{\"why\":\"frame 3 has no raw in scan.json\"}"));
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":1,"
           "\"names\":[\"01.jpg\",\"01-2.jpg\",\"01-3.jpg\",\"thumbs\"]}",
           SCAN);
  CHECK(view_output_contains(qx_library_view_frame, input,
                             "\"jpg_path\":\"out/01-4.jpg\","
                             "\"thumb_path\":\"out/thumbs/01.jpg\","
                             "\"jpg_name\":\"01-4.jpg\""));
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":1}",
           SCAN);
  CHECK(view_output_contains(qx_library_view_frame, input,
                             "\"jpg_path\":\"out/01.jpg\""));
  CHECK(view_gives_exactly(
    qx_library_view_frame,
    "{\"read\":{\"state\":\"broken\",\"why\":\"no scan.json\","
    "\"scan\":null},\"n\":1}",
    "{\"why\":\"scan.json broken: no scan.json\"}"));
}

static void test_editor(void) {
  CHECK(
    view_output_contains(qx_library_view_editor,
                         "{\"stock\":\"generic-neg\",\"look\":\"\",\"frame\":{"
                         "\"out\":null}}",
                         "{\"state\":\"not rendered\",\"films\":[{\"id\":"
                         "\"generic-neg\",\"name\":\"Generic colour negative\","
                         "\"selected\":true}"));
  CHECK(
    view_gives_exactly(qx_library_view_editor,
                       "{\"stock\":\"nothing\",\"look\":\"x\",\"frame\":{}}",
                       "{\"state\":\"not rendered\",\"films\":[],\"own\":\"No "
                       "papers for this film\",\"own_selected\":false,"
                       "\"papers\":[]}"));
}

static void test_fit_turn_0_swaps_the_sides_at_2_px_per_css_px(void) {
  CHECK(view_gives_exactly(qx_library_view_fit,
                           "{\"bed_width\":808,\"bed_height\":608,\"dpr\":2,"
                           "\"compare\":false,\"rotate\":0,\"width\":3000,"
                           "\"height\":2000}",
                           "{\"width\":1600,\"height\":1200,\"edge\":1200}"));
}

static void test_fit_without_room_asks_for_edge_0(void) {
  CHECK(view_gives_exactly(qx_library_view_fit,
                           "{\"bed_width\":8,\"bed_height\":608,\"dpr\":1,"
                           "\"compare\":true,\"rotate\":90,\"width\":3000,"
                           "\"height\":2000}",
                           "{\"width\":-8,\"height\":580,\"edge\":0}"));
}

static void test_canvas_of_exif_orientation_6_swaps_the_sides(void) {
  CHECK(
    view_gives_exactly(qx_library_view_canvas,
                       "{\"width\":1600,\"height\":1200,\"dpr\":2,\"prints\":["
                       "{\"w\":300,\"h\":200,\"orientation\":6}]}",
                       "[{\"width\":200,\"height\":300,\"css_width\":400,"
                       "\"css_height\":600}]"));
}

static void test_merge(void) {
  CHECK(view_gives_exactly(
    qx_library_view_merge,
    "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{"
    "\"stock\":\"a\",\"look\":\"\",\"frames\":[{\"n\":1,"
    "\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,\"detail\":"
    "{\"nr_sensor\":0,\"sharpen\":1}}]}},\"want\":{\"n\":1,"
    "\"stock\":\"b\",\"look\":\"p\",\"cmyd\":[1,2,3,4],"
    "\"rotate\":90,\"dust\":true,\"detail\":{\"nr_sensor\":1,"
    "\"nr_chroma\":2}}}",
    "{\"why\":\"\",\"scan\":{\"stock\":\"b\",\"look\":\"p\","
    "\"frames\":[{\"n\":1,\"cmyd\":[1,2,3,4],\"rotate\":90,"
    "\"dust\":true,\"detail\":{\"nr_sensor\":1,\"sharpen\":1,"
    "\"nr_chroma\":2}}]}}"));
  CHECK(view_gives_exactly(qx_library_view_merge,
                           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{"
                           "\"frames\":[]}},\"want\":{\"n\":4}}",
                           "{\"why\":\"frame 4 is no longer in scan.json\","
                           "\"scan\":null}"));
}

static void test_name(void) {
  CHECK(view_gives_exactly(
    qx_library_view_name,
    "{\"date\":\"2026-11-26\",\"names\":[\"2026-11-26_001\","
    "\"2026-11-26_0009\",\"2026-11-25_050\",\"2026-11-26_01\","
    "\"2026-11-26_002x\"]}",
    "\"2026-11-26_010\""));
  CHECK(view_gives_exactly(qx_library_view_name,
                           "{\"date\":\"2026-11-27\",\"names\":[]}",
                           "\"2026-11-27_001\""));
  CHECK(view_gives_exactly(qx_library_view_name,
                           "{\"date\":\"2026-11-26\",\"names\":[\"2026-11-26_"
                           "1000000000000000000000\"]}",
                           "\"2026-11-26_1e+21\""));
}

static void tile_ppi_reads(const char* ppi, const char* want) {
  char input[1024];
  snprintf(input, sizeof input,
           "{\"look\":{\"state\":\"ok\",\"proxy\":\"ok\",\"frames\":["
           "{\"n\":1,\"raw\":\"ok\"}],"
           "\"scan\":{\"created\":\"2026-11-26T10:00:00\",\"stock\":"
           "\"generic-neg\",\"look\":\"\",\"frames\":[{\"n\":1,\"raw\":"
           "{\"file\":\"raw/01.dng\"}}]%s%s}}}",
           ppi[0] != '\0' ? ",\"ppi\":" : "", ppi);
  CHECK(view_output_contains(qx_library_view_tiles, input, want));
}

static void test_numbers_read_as_js_string_of_number(void) {
  tile_ppi_reads("3200", "\"size\":\"3200 ppi\"");
  tile_ppi_reads("0.5", "\"size\":\"0.5 ppi\"");
  tile_ppi_reads("-0", "\"size\":\"0 ppi\"");
  tile_ppi_reads("1e20", "\"size\":\"100000000000000000000 ppi\"");
  tile_ppi_reads("1e21", "\"size\":\"1e+21 ppi\"");
  tile_ppi_reads("0.000001", "\"size\":\"0.000001 ppi\"");
  tile_ppi_reads("1.5e-7", "\"size\":\"1.5e-7 ppi\"");
  tile_ppi_reads("[1,null,2]", "\"size\":\"\"");
  tile_ppi_reads("", "\"size\":\"\"");
}

static void test_note_names_an_unknown_stock_by_its_id(void) {
  CHECK(view_output_contains(
    qx_library_view_tiles,
    "{\"look\":{\"state\":\"ok\",\"proxy\":\"ok\",\"frames\":[],"
    "\"scan\":{\"created\":\"x\",\"stock\":\"made-up\",\"look\":"
    "\"\",\"ppi\":1}}}",
    "\"note\":\"x \xc2\xb7 made-up \xc2\xb7 "));
}

static void test_look_skips_listed_entries_whose_path_is_not_text(void) {
  CHECK(view_gives_exactly(qx_library_view_look,
                           "{\"scan\":{},\"files\":[[1,null],[\"a\",null],"
                           "\"b\"]}",
                           "{\"proxy\":\"none\",\"frames\":[],"
                           "\"unknown\":[\"a\"]}"));
}

static void test_editor_frame_rendered_with_another_turn_is_out_of_date(void) {
  CHECK(view_output_contains(
    qx_library_view_editor,
    "{\"stock\":\"generic-neg\",\"look\":\"\",\"frame\":{\"cmyd\":"
    "[0,0,0,0],\"rotate\":90,\"dust\":false,\"out\":{\"stock\":"
    "\"generic-neg\",\"look\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,"
    "\"dust\":false}}}",
    "{\"state\":\"out of date\""));
  CHECK(view_output_contains(
    qx_library_view_editor,
    "{\"stock\":\"generic-neg\",\"look\":\"\",\"frame\":{\"cmyd\":"
    "[0,0,0,0],\"rotate\":0,\"dust\":false,\"out\":{\"stock\":"
    "\"generic-neg\",\"look\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,"
    "\"dust\":false}}}",
    "{\"state\":\"rendered\""));
}

static void test_merge_drops_a_choice_the_editor_left_undefined(void) {
  CHECK(view_output_contains(
    qx_library_view_merge,
    "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{\"stock\":"
    "\"a\",\"look\":\"p\",\"frames\":[{\"n\":1}]}},\"want\":{\"n\":1,"
    "\"stock\":\"b\"}}",
    "\"scan\":{\"stock\":\"b\",\"frames\":"));
}

int main(void) {
  test_words_open_library();
  test_words_without_folder_api_hide_the_picker_and_say_so_twice();
  test_words_asked_again_offer_allow_access_then_the_last_click();
  test_words_not_a_library_offer_create_library_here();
  test_words_unknown_state_leave_card_c_blank();
  test_words_refuse_input_that_is_not_json();
  test_look_sorts_unknown_by_utf16_units_surrogate_pair_first();
  test_look_skips_listed_entries_whose_path_is_not_text();
  test_tiles_note_names_when_film_paper_and_missing_balance();
  test_tiles_without_strip_balance_offer_no_render_or_edit();
  test_tiles_with_strip_balance_offer_render_and_edit();
  test_tiles_of_a_read_only_library_offer_no_render_or_edit();
  test_tiles_of_a_broken_scan_are_none();
  test_tiles_say_each_scanned_frames_ppi_and_pixels();
  test_tiles_offer_no_render_when_rendered_with_todays_libft();
  test_numbers_read_as_js_string_of_number();
  test_note_names_an_unknown_stock_by_its_id();
  test_frame();
  test_editor();
  test_editor_frame_rendered_with_another_turn_is_out_of_date();
  test_fit_turn_0_swaps_the_sides_at_2_px_per_css_px();
  test_fit_without_room_asks_for_edge_0();
  test_canvas_of_exif_orientation_6_swaps_the_sides();
  test_merge();
  test_merge_drops_a_choice_the_editor_left_undefined();
  test_name();
  return TEST_DONE();
}
