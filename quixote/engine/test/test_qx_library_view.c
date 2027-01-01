/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_holder.h"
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
    "\"path_ok\":true,\"pick_hidden\":false,"
    "\"pick_label\":\"Choose other location"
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
    "\"words\":{\"text\":\"e is not a library (x): the Library card "
    "makes one\",\"bad\":true}"));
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
  "{\"created\":\"2026-11-26T10:00:00\",\"emulsion\":\"generic-neg\","
  "\"paper\":\"\",\"ppi\":1730.5,\"proxy\":\"raw/preview.dng\",\"frames\":["
  "{\"n\":1,\"number\":1,\"name\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,"
  "\"dust\":false,"
  "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
  "\"raw\":{\"file\":\"raw/01.dng\",\"bytes\":100,\"columns\":4000,"
  "\"rows\":3000},"
  "\"out\":{\"file\":\"out/01.jpg\",\"thumb\":\"out/thumbs/01.jpg\","
  "\"libft\":\"1.0\",\"emulsion\":\"generic-neg\",\"paper\":\"\","
  "\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}},"
  "\"earlier\":[\"out/01-2.jpg\"]},"
  "{\"n\":2,\"number\":2,\"name\":\"b\",\"cmyd\":[1,0,0,0],\"rotate\":90,"
  "\"dust\":true,"
  "\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},"
  "\"raw\":{\"file\":\"raw/02_2.dng\",\"bytes\":7},\"out\":null},"
  "{\"n\":3,\"number\":3,\"name\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,"
  "\"dust\":false,"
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

static void test_the_log_and_kept_pictures_are_known_files(void) {
  char input[4096];
  snprintf(input, sizeof input,
           "{\"scan\":%s,\"files\":[[\"scan.json\",null],"
           "[\"scan.log\",5],[\"scan_2.log\",5],[\"focus/12.dng\",9],"
           "[\"raw/preview.dng\",1],[\"raw/preview2.dng\",1],"
           "[\"raw/preview_002.dng\",1],[\"raw/preview2_013.dng\",1],"
           "[\"notes.txt\",null]]}",
           SCAN);
  CHECK(view_output_contains(qx_library_view_look, input,
                             "\"unknown\":[\"notes.txt\"]}"));
}

static void tiles_input(char* input, size_t capacity, const char* proxy,
                        bool read_only) {
  snprintf(input, capacity,
           "{\"look\":{\"id\":\"x\",\"state\":\"ok\",\"why\":\"\","
           "\"scan\":%s,\"proxy\":\"%s\",\"frames\":["
           "{\"n\":1,\"raw\":\"ok\",\"out\":\"rendered\"},"
           "{\"n\":2,\"raw\":\"size changed\",\"out\":\"not rendered\"},"
           "{\"n\":3,\"raw\":\"none\",\"out\":\"not rendered\"}],"
           "\"unknown\":[\"a\",\"b\"]},\"read_only\":%s,"
           "\"writable\":true}",
           SCAN, proxy, read_only ? "true" : "false");
}

static void test_tiles_say_each_scanned_frames_ppi_and_pixels(void) {
  char input[4096];
  tiles_input(input, sizeof input, "ok", false);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"size\":\"1730.5 ppi \xc2\xb7 4000 \xc3\x97 "
                             "3000 px (12.0 MP)\""));
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"state\":\"raw changed\",\"size\":\"1730.5 "
                             "ppi\""));
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"state\":\"not scanned\",\"size\":\"\""));
}

static void test_tiles_note_names_when_film_paper_and_missing_preview(void) {
  char input[4096];
  tiles_input(input, sizeof input, "missing", false);
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "\"note\":\"2026-11-26 10:00:00 \xc2\xb7 Generic colour "
    "negative \xc2\xb7 no paper "
    "\xc2\xb7 this strip's preview is missing\""));
}

static void test_tiles_without_the_strips_preview_still_offer_edit(void) {
  char input[4096];
  tiles_input(input, sizeof input, "missing", false);
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "{\"n\":1,\"number\":1,\"label\":\"01\",\"state\":\"developed\","
    "\"size\":\"1730.5 ppi \xc2\xb7 4000 \xc3\x97 "
    "3000 px (12.0 MP)\",\"edit\":true,"
    "\"thumb\":\"out/thumbs/01.jpg\"}"));
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "{\"n\":2,\"number\":2,\"label\":\"02 b\",\"state\":\"raw changed\""));
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "\"unknown\":\"files this scan does not name (left as they "
    "are, never used): a, b\""));
}

static void test_tiles_offer_edit_on_a_whole_raw(void) {
  char input[4096];
  tiles_input(input, sizeof input, "ok", false);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\"state\":\"developed\",\"size\":\"1730.5 ppi "
                             "\xc2\xb7 4000 \xc3\x97 3000 px (12.0 MP)\","
                             "\"edit\":true"));
  CHECK(view_output_contains(
    qx_library_view_tiles, input,
    "{\"n\":3,\"number\":3,\"label\":\"03\",\"state\":\"not scanned\","
    "\"size\":\"\",\"edit\":false"));
}

static void test_tiles_of_a_read_only_library_offer_no_edit(void) {
  char input[4096];
  tiles_input(input, sizeof input, "ok", true);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "px (12.0 MP)\",\"edit\":false"));
}

static void brief_tiles_input(char* input, size_t capacity) {
  tiles_input(input, capacity, "missing", false);
  size_t length = strlen(input) - 1;
  snprintf(input + length, capacity - length, ",\"is_brief\":true}");
}

static void test_brief_tiles_hold_scanned_frames_and_only_troubles(void) {
  char input[4096];
  brief_tiles_input(input, sizeof input);
  CHECK(view_gives_exactly(
    qx_library_view_tiles, input,
    "{\"note\":\"\",\"bad\":false,\"tiles\":["
    "{\"n\":1,\"number\":1,\"label\":\"01\",\"state\":\"developed\","
    "\"trouble\":\"\","
    "\"edit\":true,\"thumb\":\"out/thumbs/01.jpg\"},"
    "{\"n\":2,\"number\":2,\"label\":\"02 b\",\"state\":\"raw changed\","
    "\"trouble\":\"raw changed\",\"edit\":false,\"thumb\":null}],"
    "\"unknown\":\"files this scan does not name (left as they are, "
    "never used): a, b\"}"));
}

static const char HOLDERS_35MM[] =
  "{\"label\":\"35mm\",\"ppi\":525,\"end_mm\":232,\"width_mm\":32}";
static const char HOLDERS_6X6[] =
  "{\"label\":\"6x6\",\"ppi\":266.6667,\"end_mm\":188.5,"
  "\"width_mm\":57.6}";

static void load_both_holders(void) {
  ft_holder_file files[] = {
    {"24x217.json", (const uint8_t*)HOLDERS_35MM, strlen(HOLDERS_35MM)},
    {"3x6x6.json", (const uint8_t*)HOLDERS_6X6, strlen(HOLDERS_6X6)}};
  CHECK(ft_load_holders(files, 2) >= 0);
}

static int cover_has(const char* previews, const char* want) {
  char input[2048];
  snprintf(input, sizeof input, "{\"previews\":[%s]}", previews);
  return view_gives_exactly(qx_library_view_cover, input, want);
}

#define STRIP_OF(holder, job, frames)                                     \
  "{\"state\":\"ok\",\"scan\":{\"holder\":{\"type\":\"" holder "\"}," job \
  "\"frames\":[" frames "]}}"
#define JOB_FRAME(n, window) \
  "[frame " n "]\\nppi = 2000\\nwindow = " window "\\n"
#define JOB(key, frames) \
  "\"" key "\":\"[strip]\\nholder = 24x217\\n" frames "\","
#define SCANNED(n, setting, made)                                           \
  "{\"n\":" n ",\"rotate\":" setting ",\"raw\":{},\"out\":{\"thumb\":\"t" n \
  "\",\"rotate\":" made "}}"
#define NOT_SCANNED(n) "{\"n\":" n ",\"raw\":null,\"out\":null}"
#define DRAWN(n, turn_back, left, top, width, height)                         \
  "{\"n\":" n ",\"thumb\":\"t" n "\",\"turn_back\":" turn_back                \
  ",\"left\":" left ",\"top\":" top ",\"width\":" width ",\"height\":" height \
  "}"
#define STRIP_DRAWN(width, width_per_height, frames)            \
  "{\"width\":" width ",\"width_per_height\":" width_per_height \
  ",\"frames\":[" frames "]}"
#define COVER(strips) "{\"words\":\"\",\"strips\":[" strips "]}"

static void test_cover_draws_frames_where_they_sit_on_the_film(void) {
  load_both_holders();
  CHECK(cover_has(
    STRIP_OF(
      "24x217",
      JOB("job", JOB_FRAME("1", "150 4 50 25") JOB_FRAME("2", "0 4 50 25")
                   JOB_FRAME("3", "75 4 50 25")),
      SCANNED("1", "0", "0") "," SCANNED("2", "0", "0") "," NOT_SCANNED("3")),
    COVER(
      STRIP_DRAWN("100.00", "8.0000",
                  DRAWN("1", "0", "75.00", "0.00", "25.00", "100.00") "," DRAWN(
                    "2", "0", "0.00", "0.00", "25.00", "100.00")))));
}

static void test_cover_keeps_the_place_of_an_unscanned_frame_at_the_end(void) {
  CHECK(cover_has(
    STRIP_OF("24x217",
             JOB("detected",
                 JOB_FRAME("1", "0 4 50 25") JOB_FRAME("2", "150 4 50 25")),
             SCANNED("1", "0", "0") "," NOT_SCANNED("2")),
    COVER(STRIP_DRAWN("100.00", "8.0000",
                      DRAWN("1", "0", "0.00", "0.00", "25.00", "100.00")))));
}

static void test_cover_turns_back_by_the_turn_the_thumbnail_was_made_with(
  void) {
  CHECK(cover_has(
    STRIP_OF("24x217",
             JOB("job", JOB_FRAME("1", "0 0 40 20") JOB_FRAME("2", "60 0 40 20")
                          JOB_FRAME("3", "160 0 40 20")),
             SCANNED("1", "0", "90") "," SCANNED("2", "90", "180") "," SCANNED(
               "3", "270", "0")),
    COVER(STRIP_DRAWN(
      "100.00", "10.0000",
      DRAWN("1", "-90", "5.00", "-50.00", "10.00", "200.00") "," DRAWN(
        "2", "-180", "30.00", "0.00", "20.00",
        "100.00") "," DRAWN("3", "0", "80.00", "0.00", "20.00", "100.00")))));
}

static void test_cover_strips_share_one_scale(void) {
  CHECK(cover_has(
    STRIP_OF(
      "24x217",
      JOB("job", JOB_FRAME("1", "0 0 50 25") JOB_FRAME("2", "150 0 50 25")),
      SCANNED("1", "0", "0") "," SCANNED(
        "2", "0", "0")) "," STRIP_OF("24x217",
                                     JOB("job", JOB_FRAME("3", "30 0 50 25")),
                                     SCANNED("3", "0", "0")),
    COVER(
      STRIP_DRAWN("100.00", "8.0000",
                  DRAWN("1", "0", "0.00", "0.00", "25.00", "100.00") "," DRAWN(
                    "2", "0", "75.00", "0.00", "25.00",
                    "100.00")) "," STRIP_DRAWN("25.00", "2.0000",
                                               DRAWN("3", "0", "0.00", "0.00",
                                                     "100.00", "100.00")))));
}

static void test_cover_of_one_short_strip_is_not_blown_up(void) {
  CHECK(cover_has(
    STRIP_OF("24x217", JOB("job", JOB_FRAME("1", "30 0 50 25")),
             SCANNED("1", "0", "0")),
    COVER(STRIP_DRAWN("50.00", "2.0000",
                      DRAWN("1", "0", "0.00", "0.00", "100.00", "100.00")))));
}

static void test_cover_without_positions_puts_frames_in_even_places(void) {
  CHECK(cover_has(
    STRIP_OF(
      "24x217", "",
      SCANNED("1", "0", "0") "," NOT_SCANNED("2") "," SCANNED("3", "0", "0")),
    COVER(
      STRIP_DRAWN("100.00", "4.6667",
                  DRAWN("1", "0", "0.00", "0.00", "32.14", "100.00") "," DRAWN(
                    "3", "0", "67.86", "0.00", "32.14", "100.00")))));
  CHECK(cover_has(
    STRIP_OF("gone", "\"job\":\"not a job\",", SCANNED("1", "0", "0")),
    COVER(STRIP_DRAWN("56.00", "1.0000",
                      DRAWN("1", "0", "0.00", "0.00", "100.00", "100.00")))));
  CHECK(cover_has(
    STRIP_OF("3x6x6", JOB("job", JOB_FRAME("1", "0 0 50 1e300")),
             SCANNED("1", "0", "0")),
    COVER(STRIP_DRAWN("56.00", "1.0000",
                      DRAWN("1", "0", "0.00", "0.00", "100.00", "100.00")))));
}

static void test_cover_leaves_out_unscanned_strips(void) {
  CHECK(cover_has(
    "{\"state\":\"ok\",\"scan\":{\"frames\":[{\"n\":1,\"raw\":null}]}},"
    "{\"state\":\"ok\",\"scan\":{\"frames\":["
    "{\"n\":3,\"raw\":{},\"out\":null}]}},"
    "{\"state\":\"broken\",\"scan\":null}",
    COVER(STRIP_DRAWN("56.00", "1.0000",
                      "{\"n\":3,\"thumb\":null,\"turn_back\":0,\"left\":0.00,"
                      "\"top\":0.00,\"width\":100.00,\"height\":100.00}"))));
}

static void test_cover_words_tell_empty_from_unreadable_and_newer(void) {
  static const char EMPTY[] = "{\"state\":\"ok\",\"scan\":{\"frames\":[]}}";
  static const char BROKEN[] = "{\"state\":\"broken\",\"scan\":null}";
  static const char NEWER[] = "{\"state\":\"read-only\",\"scan\":null}";
  char both[256];
  CHECK(cover_has(EMPTY, "{\"words\":\"nothing scanned\",\"strips\":[]}"));
  CHECK(cover_has(BROKEN, "{\"words\":\"cannot be read\",\"strips\":[]}"));
  CHECK(
    cover_has(NEWER, "{\"words\":\"made by a newer version\",\"strips\":[]}"));
  CHECK(cover_has("", "{\"words\":\"cannot be read\",\"strips\":[]}"));
  snprintf(both, sizeof both, "%s,%s", EMPTY, BROKEN);
  CHECK(cover_has(both, "{\"words\":\"cannot be read\",\"strips\":[]}"));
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
    "\"jpg_path\":\"out/02_2.jpg\","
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
                           "{\"why\":\"the frame has no raw in scan.json\"}"));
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
  CHECK(view_output_contains(
    qx_library_view_frame,
    "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{\"proxy\":null,"
    "\"frames\":[{\"n\":1,\"raw\":{\"file\":\"raw/01.dng\",\"bytes\":7}}]}},"
    "\"n\":1}",
    "{\"why\":\"\",\"raw\":\"raw/01.dng\""));
  CHECK(view_gives_exactly(
    qx_library_view_frame,
    "{\"read\":{\"state\":\"broken\",\"why\":\"no scan.json\","
    "\"scan\":null},\"n\":1}",
    "{\"why\":\"scan.json broken: no scan.json\"}"));
}

static void test_editor(void) {
  CHECK(view_output_contains(
    qx_library_view_editor,
    "{\"emulsion\":\"generic-neg\",\"paper\":\"\",\"frame\":{"
    "\"out\":null}}",
    "{\"state\":\"not developed\",\"films\":[{\"id\":"
    "\"generic-neg\",\"name\":\"Generic colour negative\","
    "\"selected\":true}"));
  CHECK(view_gives_exactly(
    qx_library_view_editor,
    "{\"emulsion\":\"nothing\",\"paper\":\"x\",\"frame\":{}}",
    "{\"state\":\"not developed\",\"films\":[],\"own\":\"No "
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
    "\"emulsion\":\"a\",\"paper\":\"\",\"frames\":[{\"n\":1,"
    "\"cmyd\":[0,0,0,0],\"tone\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
    "\"detail\":"
    "{\"nr_sensor\":0,\"nr_chroma\":3}}]}},\"want\":{\"n\":1,"
    "\"emulsion\":\"b\",\"paper\":\"p\",\"cmyd\":[1,2,3,4],\"tone\":[5,6,7,8],"
    "\"rotate\":90,\"dust\":true,\"detail\":{\"nr_sensor\":1}}}",
    "{\"why\":\"\",\"scan\":{\"emulsion\":\"b\",\"paper\":\"\","
    "\"frames\":[{\"n\":1,\"cmyd\":[1,2,3,4],\"tone\":[5,6,7,8],\"rotate\":90,"
    "\"dust\":true,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":3},"
    "\"paper\":\"p\"}]}}"));
  CHECK(view_gives_exactly(qx_library_view_merge,
                           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{"
                           "\"frames\":[]}},\"want\":{\"n\":4}}",
                           "{\"why\":\"the frame is no longer in scan.json\","
                           "\"scan\":null}"));
}

static const char TWO_FRAMES_ON_TWO_PAPERS[] =
  "\"emulsion\":\"kodak-gold-200\",\"paper\":\"kodak-endura\","
  "\"frames\":[{\"n\":1,\"raw\":{},\"paper\":\"kodak-royal\"},"
  "{\"n\":2,\"raw\":{},\"paper\":\"kodak-endura\"}]";

static void test_merge_takes_a_paper_for_the_frame_alone(void) {
  char input[1024];
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{%s}},"
           "\"want\":{\"n\":2,\"emulsion\":\"kodak-gold-200\","
           "\"paper\":\"\"}}",
           TWO_FRAMES_ON_TWO_PAPERS);
  CHECK(view_output_contains(qx_library_view_merge, input,
                             "\"paper\":\"kodak-endura\",\"frames\":[{\"n\":1,"
                             "\"raw\":{},\"paper\":\"kodak-royal\"},{\"n\":2,"
                             "\"raw\":{},\"paper\":\"\""));
}

static void test_merge_of_a_film_drops_the_papers_it_cannot_print(void) {
  char input[1024];
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{%s}},"
           "\"want\":{\"n\":2,\"emulsion\":\"generic-neg\","
           "\"paper\":\"\"}}",
           TWO_FRAMES_ON_TWO_PAPERS);
  CHECK(view_output_contains(qx_library_view_merge, input,
                             "\"paper\":\"\",\"frames\":[{\"n\":1,"
                             "\"raw\":{},\"paper\":\"\"},{\"n\":2,"));
}

static void test_tiles_note_says_when_the_papers_differ(void) {
  char input[1024];
  snprintf(input, sizeof input,
           "{\"look\":{\"state\":\"ok\",\"proxy\":\"ok\",\"frames\":[],"
           "\"scan\":{\"created\":\"x\",%s}}}",
           TWO_FRAMES_ON_TWO_PAPERS);
  CHECK(view_output_contains(qx_library_view_tiles, input,
                             "\xc2\xb7 papers differ per frame\""));
  CHECK(view_output_contains(
    qx_library_view_tiles,
    "{\"look\":{\"state\":\"ok\",\"proxy\":\"ok\",\"frames\":[],"
    "\"scan\":{\"created\":\"x\",\"emulsion\":\"e\",\"paper\":\"\","
    "\"frames\":[{\"n\":1,\"raw\":{},\"paper\":\"kodak-royal\"},"
    "{\"n\":2,\"raw\":null,\"paper\":\"\"}]}}}",
    "\xc2\xb7 on kodak-royal\""));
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
           "\"scan\":{\"created\":\"2026-11-26T10:00:00\",\"emulsion\":"
           "\"generic-neg\",\"paper\":\"\",\"frames\":[{\"n\":1,\"raw\":"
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
    "\"scan\":{\"created\":\"x\",\"emulsion\":\"made-up\",\"paper\":"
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

static void test_editor_frame_with_a_jpeg_is_rendered_whatever_its_recipe(
  void) {
  CHECK(view_output_contains(
    qx_library_view_editor,
    "{\"emulsion\":\"generic-neg\",\"paper\":\"\",\"frame\":{\"cmyd\":"
    "[0,0,0,0],\"rotate\":90,\"dust\":false,\"out\":{\"emulsion\":"
    "\"generic-neg\",\"paper\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,"
    "\"dust\":false}}}",
    "{\"state\":\"developed\""));
}

static void test_merge_drops_a_choice_the_editor_left_undefined(void) {
  CHECK(view_output_contains(
    qx_library_view_merge,
    "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{\"emulsion\":"
    "\"a\",\"frames\":[{\"n\":1,\"paper\":\"p\"}]}},\"want\":{\"n\":1,"
    "\"emulsion\":\"b\"}}",
    "\"scan\":{\"emulsion\":\"b\",\"frames\":[{\"n\":1,\"detail\":{}}]"));
}

static void test_frame_whose_raw_has_no_file_or_bytes_is_n_a(void) {
  static const char* const RAWS[] = {"{\"bytes\":7}",
                                     "{\"file\":\"raw/01.dng\"}", "true",
                                     "{\"file\":7,\"bytes\":7}"};
  for(size_t i = 0; i < sizeof RAWS / sizeof *RAWS; i++) {
    char input[512];
    snprintf(
      input, sizeof input,
      "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{"
      "\"proxy\":\"raw/preview.dng\",\"frames\":[{\"n\":1,\"raw\":%s}]}},"
      "\"n\":1}",
      RAWS[i]);
    CHECK(
      view_gives_exactly(qx_library_view_frame, input, "{\"why\":\"n/a\"}"));
  }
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
  test_the_log_and_kept_pictures_are_known_files();
  test_tiles_note_names_when_film_paper_and_missing_preview();
  test_tiles_without_the_strips_preview_still_offer_edit();
  test_tiles_offer_edit_on_a_whole_raw();
  test_tiles_of_a_read_only_library_offer_no_edit();
  test_tiles_of_a_broken_scan_are_none();
  test_brief_tiles_hold_scanned_frames_and_only_troubles();
  test_cover_draws_frames_where_they_sit_on_the_film();
  test_cover_keeps_the_place_of_an_unscanned_frame_at_the_end();
  test_cover_turns_back_by_the_turn_the_thumbnail_was_made_with();
  test_cover_strips_share_one_scale();
  test_cover_of_one_short_strip_is_not_blown_up();
  test_cover_without_positions_puts_frames_in_even_places();
  test_cover_leaves_out_unscanned_strips();
  test_cover_words_tell_empty_from_unreadable_and_newer();
  test_tiles_say_each_scanned_frames_ppi_and_pixels();
  test_numbers_read_as_js_string_of_number();
  test_note_names_an_unknown_stock_by_its_id();
  test_frame();
  test_frame_whose_raw_has_no_file_or_bytes_is_n_a();
  test_editor();
  test_editor_frame_with_a_jpeg_is_rendered_whatever_its_recipe();
  test_fit_turn_0_swaps_the_sides_at_2_px_per_css_px();
  test_fit_without_room_asks_for_edge_0();
  test_canvas_of_exif_orientation_6_swaps_the_sides();
  test_merge();
  test_merge_takes_a_paper_for_the_frame_alone();
  test_merge_of_a_film_drops_the_papers_it_cannot_print();
  test_tiles_note_says_when_the_papers_differ();
  test_merge_drops_a_choice_the_editor_left_undefined();
  test_name();
  return TEST_DONE();
}
