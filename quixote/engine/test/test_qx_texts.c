/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_texts: the page's words as the old review.js and index.html wrote
 * them (checked against them in node, numbers by JS's own String() and
 * toFixed()). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qx_texts.h"
#include "test/ftest.h"

static const int32_t CLOCK[] = {2026, 3, 7, 9, 5, 0};

/* f's text equal to want (and freed) */
static int is_text(int32_t rc, char** result, const char* want) {
  char* text = *result;
  int same = rc == 0 && text != NULL && strcmp(text, want) == 0;
  if(same == 0) printf("  got: %s\n  want: %s\n", text ? text : "-", want);
  free(text);
  *result = NULL;
  return same;
}

static void test_dng(void) {
  ft_err error;
  char* text = NULL;
  const char* frame =
    "{\"frame\":12,\"emulsion\":\"portra400\",\"holder\":"
    "\"35mm\",\"ppi\":\"3200\",\"bin\":\"\",\"scan\":"
    "\"2026-03-07a\"}";
  CHECK(is_text(qx_texts_dng(frame, strlen(frame), CLOCK, 6, &text, &error),
                &text,
                "{\"description\":\"holder=35mm ppi=3200 bin= "
                "scan=2026-03-07a emulsion=portra400 frame=12\","
                "\"date\":\"2026:03:07 09:05:00\"}"));
  const char* proxy =
    "{\"holder\":\"\",\"scan\":\"s\",\"emulsion\":\"e\","
    "\"proxy\":\"strip\"}";
  CHECK(is_text(qx_texts_dng(proxy, strlen(proxy), CLOCK, 6, &text, &error),
                &text,
                "{\"description\":\"holder= scan=s emulsion=e proxy=strip\","
                "\"date\":\"2026:03:07 09:05:00\"}"));
  CHECK(qx_texts_dng(proxy, strlen(proxy), CLOCK, 5, &text, &error) == -1);
  CHECK(qx_texts_dng("[]", 2, CLOCK, 6, &text, &error) == -1);
  CHECK(qx_texts_day(CLOCK, 6, &error) == 20260307);
  CHECK(qx_texts_day(CLOCK, 2, &error) == -1);
}

static void test_edge(void) {
  ft_err error;
  char* text = NULL;
  /* 12.25 is a tie: toFixed takes the larger (12.3), printf the even */
  const char* r =
    "{\"blocks\":[{\"block\":1,\"mm\":[5,10],\"spread\":3,"
    "\"verdict\":\"in\"},{\"block\":2,\"mm\":[10,12.5],"
    "\"at\":[1.5,2],\"spread\":12.25,\"verdict\":\"out\"},"
    "{\"block\":3,\"mm\":[15,20],\"spread\":0.05,"
    "\"verdict\":\"out\"}],\"low\":-0.04,\"high\":9.96}";
  CHECK(is_text(
    qx_texts_edge("frames 2, 3", r, strlen(r), &text, &error), &text,
    "{\"said\":[\"frames 2, 3: the holder's edge at 10-12.5 mm is out of "
    "its usual sharpness (spread 12.3 um, band -0.0-10.0): focus may have "
    "drifted\",\"frames 2, 3: the holder's edge at 15-20 mm is out of its "
    "usual sharpness (spread 0.1 um, band -0.0-10.0): focus may have "
    "drifted\"],\"marks\":[[1.5,2]]}"));
  const char* none = "{\"blocks\":[],\"low\":null,\"high\":null}";
  CHECK(is_text(qx_texts_edge("preview", none, strlen(none), &text, &error),
                &text, "{\"said\":[],\"marks\":[]}"));
  const char* no_band =
    "{\"blocks\":[{\"mm\":[0,5],\"spread\":1,"
    "\"verdict\":\"out\"}],\"low\":null}";
  CHECK(qx_texts_edge("preview", no_band, strlen(no_band), &text, &error) ==
        -1);
}

static void test_calibration(void) {
  ft_err error;
  char* text = NULL;
  const char* warn =
    "{\"bucket\":3200,\"results\":4,\"median\":-120,"
    "\"dof95\":42.5,\"warn\":1}";
  CHECK(is_text(
    qx_texts_calibration(warn, strlen(warn), false, &text, &error), &text,
    "focus calibration required at 3200: the map's median offset -120 "
    "steps is past DOF95 43"));
  CHECK(is_text(qx_texts_calibration(warn, strlen(warn), true, &text, &error),
                &text,
                "focus calibration required at 3200: no peak inside the "
                "sweep's reach"));
  const char* calm =
    "{\"bucket\":3200,\"median\":0,\"dof95\":-2.5,"
    "\"warn\":0}";
  CHECK(is_text(qx_texts_calibration(calm, strlen(calm), false, &text, &error),
                &text, ""));
}

static void test_redetect(void) {
  ft_err error;
  char* text = NULL;
  const char* shifted = "{\"n\":[4],\"shift\":[1.25,-0.75],\"text\":\"\"}";
  CHECK(is_text(qx_texts_redetect(shifted, strlen(shifted), &text, &error),
                &text, "user frames kept (film shifted 1.3, -0.8 mm)"));
  const char* kept = "{\"n\":[4],\"shift\":null}";
  CHECK(is_text(qx_texts_redetect(kept, strlen(kept), &text, &error), &text,
                "user frames kept in place: no detected frame matched"));
  const char* none = "{\"n\":[],\"shift\":null}";
  CHECK(
    is_text(qx_texts_redetect(none, strlen(none), &text, &error), &text, ""));
}

static void test_focusmap(void) {
  ft_err error;
  char* text = NULL;
  const char* none = "[]";
  const char* old = "[\"h1\",\"h2\"]";
  CHECK(
    is_text(qx_texts_focusmap_warning(NULL, none, 2, "null", 4, &text, &error),
            &text, ""));
  CHECK(is_text(
    qx_texts_focusmap_warning("line 3: bad", none, 2, "null", 4, &text, &error),
    &text, "focus map unreadable (line 3: bad): treated as empty"));
  CHECK(is_text(
    qx_texts_focusmap_warning("x", old, strlen(old), "null", 4, &text, &error),
    &text,
    "focus map: rows of h1, h2 (not a holder type): kept, "
    "unused"));
  const char* missing = "{\"state\":\"missing\",\"records\":0}";
  CHECK(is_text(qx_texts_focusmap_warning(NULL, old, strlen(old), missing,
                                          strlen(missing), &text, &error),
                &text, "no focus map: first strips will sweep"));
  const char* counted = "{\"state\":\"missing\",\"records\":2}";
  CHECK(is_text(qx_texts_focusmap_warning(NULL, none, 2, counted,
                                          strlen(counted), &text, &error),
                &text, ""));
  const char* corrupt = "{\"state\":\"corrupt\"}";
  CHECK(is_text(qx_texts_focusmap_warning(NULL, none, 2, corrupt,
                                          strlen(corrupt), &text, &error),
                &text,
                "focus map corrupt (kept as focusmap.txt.bad): starting "
                "empty, first strips will sweep"));
  const char* unsaved = "{\"state\":\"corrupt\",\"store_failed\":true}";
  CHECK(is_text(qx_texts_focusmap_warning(NULL, none, 2, unsaved,
                                          strlen(unsaved), &text, &error),
                &text,
                "focus map not saved to flash: retried at the next job "
                "end"));
}

/* the code found in end, or "" when none */
static int is_code(const char* end, const char* want) {
  size_t start = 0;
  size_t length = 0;
  if(qx_texts_find_holder_code(end, strlen(end), &start, &length) == false)
    return want[0] == 0;
  return strlen(want) == length && memcmp(end + start, want, length) == 0;
}

static void test_holder_code(void) {
  CHECK(is_code("END ok holder_code=12ab lines=3", "12ab"));
  CHECK(is_code("holder_code=none", "none"));
  CHECK(is_code("END xholder_code=1 holder_code=2", "2"));
  CHECK(is_code("END holder_code= holder_code=7\n", "7"));
  CHECK(is_code("END -holder_code=5", "5"));
  CHECK(is_code("END holder_code=", ""));
  CHECK(is_code("END", ""));
  /* JS's \s: a no-break space ends it, a non-ASCII letter does not */
  CHECK(is_code("holder_code=ab\xc2\xa0x", "ab"));
  CHECK(is_code("holder_code=a\xc3\xa9 x", "a\xc3\xa9"));
  CHECK(is_code("holder_code=a\xe2\x80\xa8x", "a"));
  CHECK(is_code("holder_code=a\xe2\x80\x8bx", "a\xe2\x80\x8bx"));
}

static void test_resolutions(void) {
  ft_err error;
  char* text = NULL;
  const char* list =
    "[{\"ppi\":1730,\"mp\":12.3,\"px\":2452,\"dmax\":null},"
    "{\"ppi\":6300,\"mp\":0.25,\"px\":8929,\"dmax\":3.45,"
    "\"dmax_scale\":6300,\"dmax_taken\":\"2026-11-16\"}]";
  CHECK(is_text(
    qx_texts_resolutions(list, strlen(list), "", &text, &error), &text,
    "[{\"ppi\":1730,\"mp\":12.300000000000001,\"px\":2452,\"dmax\":null,"
    "\"html\":\"<b>1730</b><small>ppi \xc2\xb7 12.3 MP</small><small>Dmax: "
    "#N/A</small>\",\"title\":\"Dmax: none measured yet (a preview "
    "measures it)\"},{\"ppi\":6300,\"mp\":0.25,\"px\":8929,"
    "\"dmax\":3.4500000000000002,\"dmax_scale\":6300,\"dmax_taken\":"
    "\"2026-11-16\",\"html\":\"<b>6300</b><small>ppi \xc2\xb7 0.3 "
    "MP</small><small>Dmax 3.5</small>\",\"title\":\"Dmax measured "
    "2026-11-16 at 6300 optics\"}]"));
  const char* one = "[{\"ppi\":1220.5,\"mp\":1,\"dmax\":null}]";
  CHECK(is_text(
    qx_texts_resolutions(one, strlen(one), "no burst", &text, &error), &text,
    "[{\"ppi\":1220.5,\"mp\":1,\"dmax\":null,\"html\":\"<b>1220.5"
    "</b><small>ppi \xc2\xb7 1.0 MP</small><small>Dmax: #N/A"
    "</small>\",\"title\":\"Dmax: none measured (no burst)\"}]"));
}

int main(void) {
  test_dng();
  test_edge();
  test_calibration();
  test_redetect();
  test_focusmap();
  test_holder_code();
  test_resolutions();
  return TEST_DONE();
}
