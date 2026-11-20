/* SPDX-License-Identifier: GPL-2.0-or-later */
/* strip_holder: strip.scan after a preview, for every pick and reading:
 * the holder resolved from "auto", the pick kept and a note when the
 * barcode disagrees, a second preview deciding from the first pick. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_holder_code.h"
#include "sc_run.h"
#include "strip_holder.h"
#include "test/ftest.h"

/* the landing page's strip.scan */
#define SCAN(holder)                           \
  "type = quick\nppi = 1730\nholder = " holder \
  "\nemulsion = portra400\n"                   \
  "created = 2026-11-18T21:00:00\n"

static char g_text[STRIP_HOLDER_TEXT_MAX];

static int32_t update(const char* scan_text, ft_holder_code_outcome outcome,
                      uint16_t code) {
  sc_scan_result result;
  memset(&result, 0, sizeof result);
  result.holder_code_outcome = outcome;
  result.holder_code = code;
  return strip_holder_update(scan_text, &result, g_text, sizeof g_text);
}

static void test_auto(void) {
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_FOUND, 0x770C) == 0);
  CHECK(strcmp(g_text,
               "type = quick\nppi = 1730\nholder = 24x217\n"
               "emulsion = portra400\ncreated = 2026-11-18T21:00:00\n"
               "holder_choice = auto\nholder_code = 770C\n") == 0);
  /* a holder FlexColor knows and Sancho does not */
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_FOUND, 0x7709) == 0);
  CHECK(strstr(g_text, "holder = auto\n") != NULL);
  CHECK(strstr(g_text, "holder_code = 7709\n") != NULL);
  CHECK(strstr(g_text,
               "holder_note = barcode 7709: FlexColor 60x120, not "
               "supported yet\n") != NULL);
  /* a code FlexColor does not know either */
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_FOUND, 0x1234) == 0);
  CHECK(strstr(g_text, "holder = auto\n") != NULL);
  CHECK(strstr(g_text, "holder_note = barcode 1234 unknown\n") != NULL);
  /* none read, or the lines disagreeing */
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_NO_CODE, 0) == 0);
  CHECK(strstr(g_text, "holder = auto\n") != NULL);
  CHECK(strstr(g_text, "holder_code = none\n") != NULL);
  CHECK(strstr(g_text, "holder_note = no barcode read") != NULL);
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_CONFLICT, 0) == 0);
  CHECK(strstr(g_text, "holder_code = unclear\n") != NULL);
  CHECK(strstr(g_text, "holder_note = the barcode read differently") != NULL);
}

static void test_picked(void) {
  /* the barcode agrees: no note */
  CHECK(update(SCAN("24x217"), FT_HOLDER_CODE_FOUND, 0x770C) == 0);
  CHECK(strstr(g_text, "holder = 24x217\n") != NULL);
  CHECK(strstr(g_text, "holder_choice = 24x217\n") != NULL);
  CHECK(strstr(g_text, "holder_note") == NULL);
  /* it disagrees: the pick stays, a note */
  CHECK(update(SCAN("24x217"), FT_HOLDER_CODE_FOUND, 0x7709) == 0);
  CHECK(strstr(g_text, "holder = 24x217\n") != NULL);
  CHECK(strstr(g_text,
               "holder_note = barcode 7709: FlexColor 60x120, not the "
               "24x217 picked\n") != NULL);
  CHECK(update(SCAN("24x217"), FT_HOLDER_CODE_FOUND, 0x1234) == 0);
  CHECK(strstr(g_text,
               "holder_note = barcode 1234 unknown, not the 24x217 "
               "picked\n") != NULL);
  /* nothing read off a picked holder: nothing to say */
  CHECK(update(SCAN("24x217"), FT_HOLDER_CODE_NO_CODE, 0) == 0);
  CHECK(strstr(g_text, "holder_code = none\n") != NULL);
  CHECK(strstr(g_text, "holder_note") == NULL);
}

static void test_second_preview(void) {
  char first[STRIP_HOLDER_TEXT_MAX];
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_FOUND, 0x770C) == 0);
  memcpy(first, g_text, sizeof first);
  /* the second preview reads nothing: still "auto", the old keys gone */
  CHECK(update(first, FT_HOLDER_CODE_NO_CODE, 0) == 0);
  CHECK(strstr(g_text, "holder = auto\n") != NULL);
  CHECK(strstr(g_text, "holder_choice = auto\n") != NULL);
  CHECK(strstr(g_text, "770C") == NULL);
  /* each key once */
  CHECK(strstr(strstr(g_text, "holder_choice") + 1, "holder_choice") == NULL);
  CHECK(strstr(strstr(g_text, "holder_code") + 1, "holder_code") == NULL);
  /* and read again (text and scan_text never overlap) */
  char second[STRIP_HOLDER_TEXT_MAX];
  memcpy(second, g_text, sizeof second);
  CHECK(update(second, FT_HOLDER_CODE_FOUND, 0x770C) == 0);
  CHECK(strcmp(g_text, first) == 0);
}

static void test_refused(void) {
  strcpy(g_text, "untouched");
  /* not a preview */
  CHECK(update(SCAN("auto"), FT_HOLDER_CODE_NOT_READ, 0) == -1);
  CHECK(strcmp(g_text, "untouched") == 0);
  /* no holder line */
  CHECK(update("type = quick\n", FT_HOLDER_CODE_FOUND, 0x770C) == -1);
  /* too small */
  sc_scan_result result;
  memset(&result, 0, sizeof result);
  result.holder_code_outcome = FT_HOLDER_CODE_FOUND;
  result.holder_code = 0x770C;
  char small[40];
  CHECK(strip_holder_update(SCAN("auto"), &result, small, sizeof small) == -1);
}

int main(void) {
  test_auto();
  test_picked();
  test_second_preview();
  test_refused();
  return TEST_DONE();
}
