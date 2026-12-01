/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_scan_record: the open scan's record as review.js made and changed
 * it (the page's objects, JSON.stringify'd: the texts below). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_scan_record.h"
#include "test/ftest.h"

/* a frame's entry as review.js made it, n and the rest after */
#define ENTRY(n, rest)                                               \
  "{\"n\":" n                                                        \
  ",\"decision\":\"pending\",\"ppi\":null,\"peek\":null,"            \
  "\"name\":\"\",\"emulsion\":null,\"cmyd\":[0,0,0,0],\"rotate\":0," \
  "\"dust\":false,\"detail\":{\"nr_sensor\":1,\"nr_chroma\":2,"      \
  "\"nr_grain\":0,\"sharpen\":0},\"focus\":null,\"raw\":null," rest "}"
#define PLAIN "\"failed\":null,\"out\":null"

/* whether got is want, said when not; got freed */
static int is(char* got, const char* want) {
  int same = got != NULL && strcmp(got, want) == 0;
  if(same == 0) fprintf(stderr, "got  %s\nwant %s\n", got, want);
  free(got);
  return same;
}

/* frames changed by change */
static char* change(const char* frames, const char* change_text) {
  ft_err error;
  char* text = qx_scan_record_change(frames, strlen(frames), change_text,
                                     strlen(change_text), &error);
  if(text == NULL) fprintf(stderr, "refused: %s\n", error.message);
  return text;
}

static void test_new(void) {
  const char* args =
    "{\"created\":[2026,1,5,9,7,3],\"sancho\":\"0.9\","
    "\"holder\":\"auto\",\"ppi\":1730,\"jpeg\":true,"
    "\"stock\":\"portra400\"}";
  ft_err error;
  CHECK(is(qx_scan_record_new(args, strlen(args), "1.2", &error),
           "{\"schema\":4,\"created\":\"2026-01-05T09:07:03\","
           "\"versions\":{\"libft\":\"1.2\",\"sancho\":\"0.9\"},"
           "\"holder\":{\"choice\":\"auto\",\"type\":null,\"code\":null,"
           "\"note\":\"\"},\"ppi\":1730,\"jpeg\":true,\"stock\":\"portra400\","
           "\"look\":\"\",\"proxy\":null,\"detected\":null,\"job\":null,"
           "\"focus\":null,\"frames\":[]}"));
  /* undefined (missing) left out; a year as it is */
  const char* bare = "{\"created\":[999,12,31,23,59,59],\"holder\":\"x\"}";
  char* text = qx_scan_record_new(bare, strlen(bare), "1", &error);
  CHECK(text != NULL &&
        strstr(text, "\"created\":\"999-12-31T23:59:59\"") &&
        strstr(text, "\"versions\":{\"libft\":\"1\"},") &&
        strstr(text, "\"note\":\"\"},\"look\""));
  free(text);
  CHECK(qx_scan_record_new("{}", 2, "1", &error) == NULL);
}

static void test_entries(void) {
  /* made when missing, in order of number */
  CHECK(
    is(change("[" ENTRY("3", PLAIN) "]",
              "{\"op\":\"failed\",\"n\":1,\"why\":\"gone\"}"),
       "{\"frames\":[" ENTRY("1", "\"failed\":\"gone\",\"out\":null") "," ENTRY(
         "3", PLAIN) "],\"gone\":[],\"film\":false}"));
  /* sync: defaults by JS's ||, the print once read, the film */
  CHECK(is(change("[]",
                  "{\"op\":\"sync\",\"frames\":[{\"n\":2,"
                  "\"decision\":\"\",\"ppi\":0,\"peek\":1,"
                  "\"dust\":true,\"detail\":{\"nr_sensor\":0,"
                  "\"nr_chroma\":0,\"nr_grain\":0,\"sharpen\":0},"
                  "\"print\":{\"cmyd\":[1,0,0,0],\"rotate\":90}}],"
                  "\"film\":{\"emulsion\":\"e\",\"paper\":\"\"}}"),
           "{\"frames\":[{\"n\":2,\"decision\":\"pending\",\"ppi\":null,"
           "\"peek\":1,\"name\":\"\",\"emulsion\":null,\"cmyd\":[1,0,0,0],"
           "\"rotate\":90,\"dust\":true,\"detail\":{\"nr_sensor\":0,"
           "\"nr_chroma\":0,\"nr_grain\":0,\"sharpen\":0},\"focus\":null,"
           "\"raw\":null," PLAIN "}],\"gone\":[],\"film\":true,"
           "\"stock\":\"e\",\"look\":\"\"}"));
  /* prune: a file's record keeps an entry */
  CHECK(is(
    change("[" ENTRY("1", PLAIN) "," ENTRY("2", PLAIN) "," ENTRY(
             "3", "\"failed\":\"x\",\"out\":null") "]",
           "{\"op\":\"prune\",\"keep\":[1]}"),
    "{\"frames\":[" ENTRY("1", PLAIN) "," ENTRY(
      "3", "\"failed\":\"x\",\"out\":null") "],\"gone\":[],\"film\":false}"));
}

static void test_files(void) {
  /* a rescan's DNG: the older one gone, failed null */
  char* text = change(
    "[{\"n\":1,\"raw\":{\"file\":\"raw/01.dng\"},"
    "\"failed\":\"x\"}]",
    "{\"op\":\"raw\",\"n\":1,\"base\":\"01_2\","
    "\"bytes\":5,\"sha256\":\"s\",\"task\":7,\"boot\":0}");
  CHECK(is(text,
           "{\"frames\":[{\"n\":1,\"raw\":{\"file\":\"raw/01_2.dng\","
           "\"bytes\":5,\"sha256\":\"s\",\"task\":7,\"boot\":0},"
           "\"failed\":null}],\"gone\":[\"raw/01.dng\"],"
           "\"film\":false}"));
  /* a JPEG: the older one and its thumb gone; existing only */
  CHECK(
    is(change("[{\"n\":1,\"out\":{\"file\":\"out/01.jpg\","
              "\"thumb\":\"out/thumbs/01.jpg\"}}]",
              "{\"op\":\"out\",\"n\":1,\"out\":{\"file\":\"out/01_2.jpg\"}}"),
       "{\"frames\":[{\"n\":1,\"out\":{\"file\":\"out/01_2.jpg\"}}],"
       "\"gone\":[\"out/01.jpg\",\"out/thumbs/01.jpg\"],\"film\":false}"));
  CHECK(is(change("[]",
                  "{\"op\":\"out\",\"n\":1,\"out\":{},"
                  "\"existing\":true}"),
           "{\"frames\":[],\"gone\":[],\"film\":false}"));
  ft_err error;
  const char* args =
    "{\"base\":\"02\",\"libft\":\"1\",\"stock\":\"s\","
    "\"look\":\"\",\"cmyd\":[0,0,0,0],\"rotate\":0,"
    "\"detail\":{\"nr_sensor\":1}}";
  CHECK(is(qx_scan_record_out(args, strlen(args), &error),
           "{\"file\":\"out/02.jpg\",\"thumb\":\"out/thumbs/02.jpg\","
           "\"libft\":\"1\",\"stock\":\"s\",\"look\":\"\","
           "\"cmyd\":[0,0,0,0],\"rotate\":0,\"dust\":false,"
           "\"detail\":{\"nr_sensor\":1}}"));
}

static void test_focus(void) {
  CHECK(is(change("[{\"n\":2,\"focus\":null}]",
                  "{\"op\":\"focus\",\"frames\":[2],\"offset\":-3,"
                  "\"scale\":20760,\"source\":\"search\",\"sweep\":[-20,0]}"),
           "{\"frames\":[{\"n\":2,\"focus\":{\"offset\":-3,\"scale\":20760,"
           "\"source\":\"search\",\"sweep\":[-20,0],\"stats\":\"\"}}],"
           "\"gone\":[],\"film\":false}"));
  /* stats: onto a focus there only, never a new entry */
  CHECK(is(change("[{\"n\":2,\"focus\":{\"stats\":\"\"}},{\"n\":3,"
                  "\"focus\":null}]",
                  "{\"op\":\"stats\",\"frames\":[2,3,4],\"stats\":\"a\"}"),
           "{\"frames\":[{\"n\":2,\"focus\":{\"stats\":\"a\"}},{\"n\":3,"
           "\"focus\":null}],\"gone\":[],\"film\":false}"));
  CHECK(change("[]", "{\"op\":\"x\"}") == NULL);
  CHECK(change("{}", "{\"op\":\"prune\"}") == NULL);
}

static void test_decode(void) {
  const char* frames =
    "[{\"n\":3,\"decision\":\"confirmed\",\"ppi\":null,\"peek\":0,"
    "\"dust\":true,\"detail\":{\"b\":1,\"a\":2},\"raw\":{\"file\":\"r\","
    "\"boot\":5,\"task\":9},\"failed\":null},{\"n\":1,\"decision\":"
    "\"skipped\",\"ppi\":3200,\"peek\":null,\"dust\":false,\"detail\":{},"
    "\"raw\":{\"task\":2},\"failed\":\"x\"},{\"n\":2,\"decision\":"
    "\"pending\",\"ppi\":null,\"peek\":null,\"dust\":false,\"detail\":{},"
    "\"raw\":{\"task\":4},\"failed\":null}]";
  ft_err error;
  CHECK(is(qx_scan_record_decode(frames, strlen(frames), &error),
           "{\"dec\":{\"3\":\"confirmed\",\"1\":\"skipped\",\"2\":\"pending\"},"
           "\"ppi\":{\"1\":3200},\"peek\":{\"3\":0},\"dust\":{\"3\":true},"
           "\"detail\":{\"3\":{\"b\":1,\"a\":2},\"1\":{},\"2\":{}},"
           "\"ledger\":[[5,9,3],[null,2,1],[null,4,2]],\"failed\":[1],"
           "\"landed\":[2,3]}"));
}

static void test_print(void) {
  const char* scan =
    "{\"stock\":\"portra400\",\"look\":\"\",\"frames\":[{\"n\":1,"
    "\"cmyd\":[0,0,0,0],\"rotate\":0,\"name\":\"\"},{\"n\":2,"
    "\"cmyd\":[0,-1,0,0],\"rotate\":90,\"name\":\"x\"}]}";
  qx_scan_record_print print;
  ft_err error;
  CHECK(qx_scan_record_print_read(scan, strlen(scan), &print, &error) == 0);
  CHECK(strcmp(print.stock, "portra400") == 0 && print.look == NULL);
  CHECK(print.frame_count == 2);
  CHECK(print.frames[0].has_clicks == false &&
        print.frames[0].has_rotate == false &&
        print.frames[0].name == NULL);
  CHECK(print.frames[1].has_clicks &&
        print.frames[1].cmyd[1] == -1 &&
        print.frames[1].rotate == 90 &&
        strcmp(print.frames[1].name, "x") == 0);
  qx_scan_record_print_free(&print);
  /* a lone surrogate as the page's TextEncoder gave it: U+FFFD */
  const char* lone =
    "{\"stock\":\"s\",\"frames\":[{\"n\":1,\"cmyd\":[],"
    "\"name\":\"a\\ud800\"}]}";
  CHECK(qx_scan_record_print_read(lone, strlen(lone), &print, &error) == 0);
  CHECK(strcmp(print.frames[0].name, "a\xef\xbf\xbd") == 0);
  qx_scan_record_print_free(&print);
  CHECK(qx_scan_record_print_read("{\"frames\":1}", 12, &print, &error) == -1);
}

int main(void) {
  test_new();
  test_entries();
  test_files();
  test_focus();
  test_decode();
  test_print();
  return TEST_DONE();
}
