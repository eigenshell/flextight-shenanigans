/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_library_view: the library's words, a scan's look and tiles, a
 * frame's checks, the editor's panel, fit and save, and a new scan's id,
 * as the page's JS gave them (cross-checked in node against the old JS;
 * tests/test_ftweb.py runs them through the worker). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_library_view.h"
#include "test/ftest.h"

/* a view call on input: its text equals want exactly */
static int said_is(char* (*view)(const char*, size_t, ft_err*),
                   const char* input, const char* want) {
  ft_err error;
  char* got = view(input, strlen(input), &error);
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "said %s\nwant %s\n", got, want);
  free(got);
  return same;
}

/* a view call on input: its text holds part */
static int said_has(char* (*view)(const char*, size_t, ft_err*),
                    const char* input, const char* part) {
  ft_err error;
  char* got = view(input, strlen(input), &error);
  int has = got != NULL && strstr(got, part) != NULL;
  if(has == 0) fprintf(stderr, "said %s\nwithout %s\n", got, part);
  free(got);
  return has;
}

static void test_words(void) {
  CHECK(said_is(qx_library_view_words,
                "{\"api\":true,\"dir\":\"lib\",\"perm\":\"granted\","
                "\"state\":\"library\",\"why\":\"\",\"said\":\"\","
                "\"said_bad\":false}",
                "{\"card\":{\"path\":\"lib\",\"path_none\":false,"
                "\"pick_hidden\":false,\"pick_label\":\"Choose another"
                "\xe2\x80\xa6\",\"make_hidden\":true,\"allow_hidden\":true,"
                "\"text\":\"library open: read and write allowed\","
                "\"bad\":false},\"viewer\":{\"words\":null,"
                "\"allow\":false}}"));
  /* no API: no picker, said in both */
  CHECK(said_has(qx_library_view_words, "{\"api\":false,\"dir\":null}",
                 "\"pick_hidden\":true"));
  CHECK(said_has(qx_library_view_words, "{\"api\":false,\"dir\":null}",
                 "\"words\":{\"text\":\"" QX_LIBRARY_VIEW_NO_API
                 "\",\"bad\":true}"));
  /* asked again: Allow access; a cancelled click after it */
  CHECK(said_has(qx_library_view_words,
                 "{\"api\":true,\"dir\":\"lib\",\"perm\":\"prompt\","
                 "\"state\":\"\",\"why\":\"\",\"said\":\"choosing "
                 "cancelled: nothing changed\",\"said_bad\":false}",
                 "\"allow_hidden\":false,\"text\":\"remembered: the browser "
                 "asks once more after a restart: Allow access (Chrome: "
                 "\xe2\x80\x9c"
                 "Allow on every visit\xe2\x80\x9d keeps it allowed) "
                 "\xc2\xb7 choosing cancelled: nothing changed\","
                 "\"bad\":false}"));
  CHECK(said_has(qx_library_view_words,
                 "{\"api\":true,\"dir\":\"lib\",\"perm\":\"prompt\"}",
                 "\"allow\":true}"));
  /* not a library: Create library here */
  CHECK(said_has(qx_library_view_words,
                 "{\"api\":true,\"dir\":\"e\",\"perm\":\"granted\","
                 "\"state\":\"not-a-library\",\"why\":\"no library.json in "
                 "this folder\",\"said\":\"\",\"said_bad\":false}",
                 "\"make_hidden\":false"));
  CHECK(said_has(qx_library_view_words,
                 "{\"api\":true,\"dir\":\"e\",\"perm\":\"granted\","
                 "\"state\":\"not-a-library\",\"why\":\"x\"}",
                 "\"words\":{\"text\":\"e is not a library (x): card C makes "
                 "one\",\"bad\":true}"));
  /* a state this page does not know: no words on card C */
  CHECK(said_has(qx_library_view_words,
                 "{\"api\":true,\"dir\":\"e\",\"perm\":\"granted\","
                 "\"state\":\"odd\",\"why\":\"\"}",
                 "\"text\":\"\",\"bad\":false},\"viewer\":{\"words\":{"
                 "\"text\":\"e: not opened\",\"bad\":true}"));
  ft_err error;
  CHECK(qx_library_view_words("{", 1, &error) == NULL);
}

static const char SCAN[] =
  "{\"created\":\"2026-11-26T10:00:00\",\"stock\":\"generic-neg\","
  "\"look\":\"\",\"ppi\":1730.5,\"proxy\":\"raw/strip.dng\",\"frames\":["
  "{\"n\":1,\"name\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2},"
  "\"raw\":{\"file\":\"raw/01.dng\",\"bytes\":100},"
  "\"out\":{\"file\":\"out/01.jpg\",\"thumb\":\"out/thumbs/01.jpg\","
  "\"libft\":\"1.0\",\"stock\":\"generic-neg\",\"look\":\"\","
  "\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2}}},"
  "{\"n\":2,\"name\":\"b\",\"cmyd\":[1,0,0,0],\"rotate\":90,\"dust\":true,"
  "\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},"
  "\"raw\":{\"file\":\"raw/02_2.dng\",\"bytes\":7},\"out\":null},"
  "{\"n\":3,\"name\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
  "\"detail\":{\"nr_sensor\":0,\"nr_chroma\":0},\"raw\":null,"
  "\"out\":null}]}";

static void test_look(void) {
  char input[4096];
  snprintf(input, sizeof input,
           "{\"scan\":%s,\"files\":[[\"scan.json\",null],"
           "[\"raw/01.dng\",100],[\"out/01.jpg\",null],"
           "[\"out/thumbs/01.jpg\",null],[\"raw/02_2.dng\",8],"
           "[\"z\",null],[\"\xef\xbd\x81\",null],[\"\xf0\x9f\x98\x80\",null],"
           "[\"B\",null]]}",
           SCAN);
  /* sorted by UTF-16 units: U+1F600 (a surrogate pair) before U+FF41 */
  CHECK(said_is(qx_library_view_look, input,
                "{\"proxy\":\"missing\",\"frames\":["
                "{\"n\":1,\"raw\":\"ok\",\"out\":\"rendered\"},"
                "{\"n\":2,\"raw\":\"size changed\",\"out\":\"not rendered\"},"
                "{\"n\":3,\"raw\":\"none\",\"out\":\"not rendered\"}],"
                "\"unknown\":[\"B\",\"z\",\"\xf0\x9f\x98\x80\","
                "\"\xef\xbd\x81\"]}"));
}

static void test_tiles(void) {
  char input[4096];
  snprintf(input, sizeof input,
           "{\"look\":{\"id\":\"x\",\"state\":\"ok\",\"why\":\"\","
           "\"scan\":%s,\"proxy\":\"missing\",\"frames\":["
           "{\"n\":1,\"raw\":\"ok\",\"out\":\"rendered\"},"
           "{\"n\":2,\"raw\":\"size changed\",\"out\":\"not rendered\"},"
           "{\"n\":3,\"raw\":\"none\",\"out\":\"not rendered\"}],"
           "\"unknown\":[\"a\",\"b\"]},\"read_only\":false,"
           "\"writable\":true,\"libft\":\"1.1\"}",
           SCAN);
  CHECK(said_has(qx_library_view_tiles, input,
                 "\"note\":\"2026-11-26 10:00:00 \xc2\xb7 Generic colour "
                 "negative \xc2\xb7 the stock's own print \xc2\xb7 1730.5 ppi "
                 "\xc2\xb7 raw/strip.dng (the strip's balance) is missing: "
                 "no frame can be rendered\""));
  /* the strip's balance missing: nothing to render or edit */
  CHECK(said_has(qx_library_view_tiles, input,
                 "{\"n\":1,\"label\":\"01\",\"state\":\"rendered\","
                 "\"text\":\"rendered with libft 1.0 (today 1.1)\","
                 "\"render\":\"\",\"edit\":false,"
                 "\"thumb\":\"out/thumbs/01.jpg\"}"));
  CHECK(said_has(qx_library_view_tiles, input,
                 "{\"n\":2,\"label\":\"02 b\",\"state\":\"raw changed\""));
  CHECK(said_has(qx_library_view_tiles, input,
                 "\"unknown\":\"files this scan does not name (left as they "
                 "are, never used): a, b\""));
  char* proxy_ok = strstr(input, "\"proxy\":\"missing\"");
  memcpy(proxy_ok, "\"proxy\":\"ok\"     ", 17);
  CHECK(said_has(qx_library_view_tiles, input,
                 "\"render\":\"Update look\",\"edit\":true"));
  CHECK(said_has(qx_library_view_tiles, input,
                 "{\"n\":3,\"label\":\"03\",\"state\":\"not scanned\","
                 "\"text\":\"not scanned\",\"render\":\"\",\"edit\":false"));
  CHECK(said_is(qx_library_view_tiles,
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
  CHECK(said_is(qx_library_view_frame, input,
                "{\"why\":\"\",\"raw\":\"raw/02_2.dng\",\"bytes\":7,"
                "\"proxy\":\"raw/strip.dng\",\"jpg\":\"out/02_2.jpg\","
                "\"thumb\":\"out/thumbs/02_2.jpg\",\"jpg_name\":\"02_2.jpg\","
                "\"thumb_name\":\"02_2.jpg\"}"));
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":2,"
           "\"size\":9}",
           SCAN);
  CHECK(said_is(qx_library_view_frame, input,
                "{\"why\":\"raw/02_2.dng is 9 bytes, scan.json recorded 7: "
                "it changed since the scan\"}"));
  snprintf(input, sizeof input,
           "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":%s},\"n\":3}",
           SCAN);
  CHECK(said_is(qx_library_view_frame, input,
                "{\"why\":\"frame 3 has no raw in scan.json\"}"));
  CHECK(said_is(qx_library_view_frame,
                "{\"read\":{\"state\":\"broken\",\"why\":\"no scan.json\","
                "\"scan\":null},\"n\":1}",
                "{\"why\":\"scan.json broken: no scan.json\"}"));
}

static void test_editor(void) {
  CHECK(said_has(qx_library_view_editor,
                 "{\"stock\":\"generic-neg\",\"look\":\"\",\"frame\":{"
                 "\"out\":null}}",
                 "{\"state\":\"not rendered\",\"films\":[{\"id\":"
                 "\"generic-neg\",\"name\":\"Generic colour negative\","
                 "\"selected\":true}"));
  CHECK(said_is(qx_library_view_editor,
                "{\"stock\":\"nothing\",\"look\":\"x\",\"frame\":{}}",
                "{\"state\":\"not rendered\",\"films\":[],\"own\":\"No "
                "papers for this film\",\"own_selected\":false,"
                "\"papers\":[]}"));
}

static void test_fit(void) {
  /* turn 0: the sides swap; 2 px per CSS px */
  CHECK(said_is(qx_library_view_fit,
                "{\"bed_width\":808,\"bed_height\":608,\"dpr\":2,"
                "\"compare\":false,\"rotate\":0,\"width\":3000,"
                "\"height\":2000}",
                "{\"width\":1600,\"height\":1200,\"edge\":1200}"));
  CHECK(said_is(qx_library_view_fit,
                "{\"bed_width\":8,\"bed_height\":608,\"dpr\":1,"
                "\"compare\":true,\"rotate\":90,\"width\":3000,"
                "\"height\":2000}",
                "{\"width\":-8,\"height\":580,\"edge\":0}"));
  CHECK(said_is(qx_library_view_canvas,
                "{\"width\":1600,\"height\":1200,\"dpr\":2,\"prints\":["
                "{\"w\":300,\"h\":200,\"orientation\":6}]}",
                "[{\"width\":200,\"height\":300,\"css_width\":400,"
                "\"css_height\":600}]"));
}

static void test_merge(void) {
  CHECK(said_is(qx_library_view_merge,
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
  CHECK(said_is(qx_library_view_merge,
                "{\"read\":{\"state\":\"ok\",\"why\":\"\",\"scan\":{"
                "\"frames\":[]}},\"want\":{\"n\":4}}",
                "{\"why\":\"frame 4 is no longer in scan.json\","
                "\"scan\":null}"));
}

static void test_name(void) {
  CHECK(said_is(qx_library_view_name,
                "{\"date\":\"2026-11-26\",\"names\":[\"2026-11-26_001\","
                "\"2026-11-26_0009\",\"2026-11-25_050\",\"2026-11-26_01\","
                "\"2026-11-26_002x\"]}",
                "\"2026-11-26_010\""));
  CHECK(said_is(qx_library_view_name, "{\"date\":\"2026-11-27\",\"names\":[]}",
                "\"2026-11-27_001\""));
  CHECK(said_is(qx_library_view_name,
                "{\"date\":\"2026-11-26\",\"names\":[\"2026-11-26_"
                "1000000000000000000000\"]}",
                "\"2026-11-26_1e+21\""));
}

int main(void) {
  test_words();
  test_look();
  test_tiles();
  test_frame();
  test_editor();
  test_fit();
  test_merge();
  test_name();
  return TEST_DONE();
}
