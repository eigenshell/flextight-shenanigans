/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_focusmap: keys (bucket, block, holder id), the text format (pinned:
 * spec 2026-11-14 focus map, section 1), merge (all or none), records,
 * the bow fill, spread and the calibration median. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_focusmap.h"
#include "test/ftest.h"

/* the spec's example, in key order */
static const char CANONICAL[] =
  "# focusmap 1\n"
  "# holder scale block offset conf date\n"
  "24x217 4000 12 -350 3 20261114\n"
  "24x217 4000 13 -300 1 20261114\n"
  "24x217 4000 20 -410 1 20261113 suspect\n";

static ft_focusmap g_map;
static char g_text[FT_FOCUSMAP_TEXT_MAX];

static ft_focusmap_result parse(const char* text) {
  ft_err error;
  error.message[0] = 0;
  return ft_parse_focusmap(&g_map, text, strlen(text), &error);
}

static void test_keys(void) {
  /* nearest 50 of ppi x bin */
  CHECK(ft_get_focusmap_bucket(1724.9, 1) == 1700);
  CHECK(ft_get_focusmap_bucket(1725.0, 1) == 1750);
  CHECK(ft_get_focusmap_bucket(525.0, 12) == 6300);
  CHECK(ft_get_focusmap_bucket(1729.0, 1) == 1750);
  CHECK(ft_get_focusmap_bucket(2117.0, 1) == 2100);
  /* the planner clamps to FT_SCALE_MIN_PPI; the bucket does not */
  CHECK(ft_get_focusmap_bucket(1220.0, 1) == 1200);
  /* floor(y / 5) along the strip */
  CHECK(ft_get_focusmap_block(4.99) == 0);
  CHECK(ft_get_focusmap_block(5.0) == 1);
  CHECK(ft_get_focusmap_block(217.0) == 43);
  CHECK(ft_get_focusmap_block(-0.1) == -1);
  CHECK(ft_get_focusmap_block(NAN) == -1);
  /* [A-Za-z0-9._-], 1..31 */
  CHECK(ft_is_focusmap_holder("24x217"));
  CHECK(ft_is_focusmap_holder("a.b_c-D9"));
  CHECK(ft_is_focusmap_holder("0123456789012345678901234567890"));
  CHECK(!ft_is_focusmap_holder("01234567890123456789012345678901"));
  CHECK(!ft_is_focusmap_holder(""));
  CHECK(!ft_is_focusmap_holder("a b"));
  CHECK(!ft_is_focusmap_holder("x/y"));
  CHECK(!ft_is_focusmap_holder(NULL));
}

static void test_parse_format(void) {
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  CHECK(g_map.count == 3);
  CHECK(strcmp(g_map.cells[0].holder, "24x217") == 0);
  CHECK(g_map.cells[0].bucket == 4000 && g_map.cells[0].block == 12);
  CHECK(g_map.cells[0].offset == -350 && g_map.cells[0].conf == 3);
  CHECK(g_map.cells[0].date == 20261114 && !g_map.cells[0].is_suspect);
  CHECK(g_map.cells[2].is_suspect && g_map.cells[2].conf == 1);
  /* round trip: the canonical text back byte for byte */
  size_t length = ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(length == strlen(CANONICAL));
  CHECK(strcmp(g_text, CANONICAL) == 0);
  /* out of order, comments, blank lines and \r: the same map */
  CHECK(parse("# focusmap 1\r\n\n24x217 4000 20 -410 1 20261113 suspect\n"
              "# a note\n24x217 4000 13 -300 1 20261114\r\n"
              "24x217 4000 12 -350 3 20261114") == FT_FOCUSMAP_OK);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, CANONICAL) == 0);
  /* conf 0 is suspect: the word is written */
  CHECK(parse("# focusmap 1\nh 3000 2 15 0 20261101\n") == FT_FOCUSMAP_OK);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strstr(g_text, "h 3000 2 15 0 20261101 suspect\n") != NULL);
  /* nothing at all: an empty map */
  CHECK(ft_parse_focusmap(&g_map, "", 0, NULL) == FT_FOCUSMAP_OK);
  CHECK(g_map.count == 0);
  /* cut short: the length it needs, the text NUL-terminated */
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  char small[20];
  CHECK(ft_format_focusmap(&g_map, small, sizeof small) == strlen(CANONICAL));
  CHECK(strlen(small) == sizeof small - 1);
}

static void test_corrupt(void) {
  ft_err error;
  const char* bad[] = {
    "24x217 4000 12 -350 3 20261114\n",
    "# focusmap 2\n",
    "# focusmap 1\n24x217 4000 x -350 3 20261114\n",
    "# focusmap 1\n24x217 4025 12 -350 3 20261114\n",
    "# focusmap 1\n24x217 4000 12 -350 3 20261314\n",
    "# focusmap 1\n24x217 4000 12 -350 3 20261114 maybe\n",
    "# focusmap 1\n24x217 4000 12 -\n",
    "# focusmap 1\n24x217 4000 12\n",
  };
  const char* why[] = {
    "focusmap: the first line is not # focusmap 1",
    "focusmap: version 2, this reads 1",
    "focusmap line 2: block: a whole number 0..999",
    "focusmap line 2: scale: a multiple of 50, 50..99950",
    "focusmap line 2: date: YYYYMMDD",
    "focusmap line 2: only suspect may follow the date",
    "focusmap line 2: a delete line in the file",
    ("focusmap line 2: a cell is: holder scale block offset conf date "
     "[suspect]"),
  };
  for(size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
    CHECK(ft_parse_focusmap(&g_map, bad[index], strlen(bad[index]), &error) ==
          FT_FOCUSMAP_BAD);
    /* a corrupt file is an empty map, whole */
    CHECK(g_map.count == 0);
    CHECK(strcmp(error.message, why[index]) == 0);
  }
}

static ft_focusmap_result merge(const char* text, uint32_t* changed) {
  ft_err error;
  return ft_merge_focusmap(&g_map, text, strlen(text), changed, &error);
}

static void test_merge(void) {
  uint32_t changed = 99;
  ft_err error;
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  /* replace, insert, delete; '#' lines are comments in a PUT */
  CHECK(merge("# focusmap 1\n24x217 4000 12 -360 4 20261115\n"
              "24x217 3000 5 100 1 20261115\n24x217 4000 13 -\n",
              &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 3 && g_map.count == 3);
  const ft_focusmap_cell* c = ft_find_focusmap_cell(&g_map, "24x217", 4000, 12);
  CHECK(c != NULL && c->offset == -360 && c->conf == 4);
  CHECK(ft_find_focusmap_cell(&g_map, "24x217", 4000, 13) == NULL);
  CHECK(ft_find_focusmap_cell(&g_map, "24x217", 3000, 5) != NULL);
  /* key order kept: 3000 before 4000 */
  CHECK(g_map.cells[0].bucket == 3000);
  /* a bad line: nothing merged, the reason names the line */
  const char* two = "24x217 4000 12 -1 1 20261115\nbad\n";
  CHECK(ft_merge_focusmap(&g_map, two, strlen(two), &changed, &error) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(error.message,
               "focusmap line 2: a cell is: holder scale block offset conf "
               "date [suspect]") == 0);
  CHECK(ft_find_focusmap_cell(&g_map, "24x217", 4000, 12)->offset == -360);
  /* deleting a missing cell: fine, nothing changed */
  CHECK(merge("x 4000 1 -\n", &changed) == FT_FOCUSMAP_OK && changed == 0);
  /* has a bucket: any cell of that holder there */
  CHECK(ft_has_focusmap_bucket(&g_map, "24x217", 4000));
  CHECK(!ft_has_focusmap_bucket(&g_map, "24x217", 3500));
  CHECK(!ft_has_focusmap_bucket(&g_map, "24x21", 4000));
}

static void test_full(void) {
  uint32_t changed;
  ft_focusmap_cell cell;
  ft_clear_focusmap(&g_map);
  for(int32_t index = 0; index < FT_FOCUSMAP_CELLS_MAX; index++) {
    CHECK(ft_record_focusmap_sweep(&g_map, "h", 50 * (1 + index / 100),
                                   index % 100, -index, 20261101,
                                   &cell) == FT_FOCUSMAP_OK);
  }
  CHECK(g_map.count == FT_FOCUSMAP_CELLS_MAX);
  CHECK(merge("h 50 0 7 1 20261102\nnew 50 0 1 1 20261102\n", &changed) ==
        FT_FOCUSMAP_FULL);
  /* nothing merged: h 50 0 kept its offset */
  CHECK(ft_find_focusmap_cell(&g_map, "h", 50, 0)->offset == 0);
  /* replacing a cell when full: fine */
  CHECK(merge("h 50 0 7 1 20261102\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(ft_record_focusmap_sweep(&g_map, "new", 50, 0, 1, 20261102, &cell) ==
        FT_FOCUSMAP_FULL);
  /* room for one: a new key twice in one body is one cell, not two */
  CHECK(merge("h 50 1 -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(g_map.count == FT_FOCUSMAP_CELLS_MAX - 1);
  CHECK(merge("new 50 0 1 1 20261102\nnew 50 0 2 1 20261102\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(g_map.count == FT_FOCUSMAP_CELLS_MAX);
  CHECK(ft_find_focusmap_cell(&g_map, "new", 50, 0)->offset == 2);
  /* two new keys for one place: full, nothing merged */
  CHECK(merge("h 50 2 -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(merge("a 50 0 1 1 20261102\nb 50 0 1 1 20261102\n"
              "a 50 0 3 1 20261102\n",
              &changed) == FT_FOCUSMAP_FULL);
  CHECK(ft_find_focusmap_cell(&g_map, "a", 50, 0) == NULL);
}

static void test_records(void) {
  ft_focusmap_cell cell;
  char line[FT_FOCUSMAP_LINE_MAX];
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  /* a sweep: offset = peak, conf 1, today; a suspect cell made good */
  CHECK(ft_record_focusmap_sweep(&g_map, "24x217", 4000, 20, -395, 20261116,
                                 &cell) == FT_FOCUSMAP_OK);
  ft_format_focusmap_cell(&cell, line);
  CHECK(strcmp(line, "24x217 4000 20 -395 1 20261116\n") == 0);
  /* a pass: conf + 1, today */
  CHECK(ft_record_focusmap_pass(&g_map, "24x217", 4000, 12, 20261116, &cell) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_cell(&cell, line);
  CHECK(strcmp(line, "24x217 4000 12 -350 4 20261116\n") == 0);
  /* no cell, or a suspect one: no pass */
  CHECK(ft_record_focusmap_pass(&g_map, "24x217", 4000, 30, 20261116, &cell) ==
        FT_FOCUSMAP_BAD);
  /* suspect: conf 0, the word, today */
  CHECK(ft_mark_focusmap_suspect(&g_map, "24x217", 4000, 13, 20261116, &cell) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_cell(&cell, line);
  CHECK(strcmp(line, "24x217 4000 13 -300 0 20261116 suspect\n") == 0);
  CHECK(ft_record_focusmap_pass(&g_map, "24x217", 4000, 13, 20261116, &cell) ==
        FT_FOCUSMAP_BAD);
  /* conf saturates */
  CHECK(merge("24x217 4000 12 -350 9999 20261116\n", &(uint32_t){0}) ==
        FT_FOCUSMAP_OK);
  CHECK(ft_record_focusmap_pass(&g_map, "24x217", 4000, 12, 20261117, &cell) ==
        FT_FOCUSMAP_OK);
  CHECK(cell.conf == 9999 && cell.date == 20261117);
  /* bad keys and dates refused */
  CHECK(ft_record_focusmap_sweep(&g_map, "a b", 4000, 1, 0, 20261116, &cell) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_sweep(&g_map, "h", 4025, 1, 0, 20261116, &cell) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_sweep(&g_map, "h", 4000, 1, 0, 20261199, &cell) ==
        FT_FOCUSMAP_BAD);
}

/* y = (b - 20)^2 - 200 at blocks 2, 20, 30, 40 (bucket 1750), a far value
 * in another bucket (3000) and a suspect cell (block 10) */
static const char BOW[] =
  "# focusmap 1\n"
  "a 1750 2 124 1 20261101\n"
  "a 1750 10 5000 0 20261101\n"
  "a 1750 20 -200 1 20261101\n"
  "a 1750 30 -100 1 20261101\n"
  "a 1750 40 200 1 20261101\n"
  "a 3000 25 9999 1 20261101\n";

static void test_fill(void) {
  int64_t offset = 0;
  CHECK(parse(BOW) == FT_FOCUSMAP_OK);
  /* least squares through an exact quadratic: the quadratic */
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 34, &offset) == 0);
  CHECK(offset == -4);
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 8, &offset) == 0);
  CHECK(offset == -56);
  /* the suspect block is a gap too, and its 5000 is not used:
   * (10 - 20)^2 - 200 */
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 10, &offset) == 0);
  CHECK(offset == -100);
  /* outside the measured span, or a measured block: no fill */
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 1, &offset) == -1);
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 41, &offset) == -1);
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 20, &offset) == -1);
  /* never across buckets: 3000 has one block */
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 3000, 26, &offset) == -1);
  /* fewer than 3 measured blocks: no fill */
  CHECK(parse("# focusmap 1\na 1750 2 124 1 20261101\n"
              "a 1750 40 200 1 20261101\n") == FT_FOCUSMAP_OK);
  CHECK(ft_fill_focusmap_gap(&g_map, "a", 1750, 20, &offset) == -1);
}

static void test_spread(void) {
  CHECK(parse(BOW) == FT_FOCUSMAP_OK);
  /* blocks 0..15: block 2 only (10 is suspect) */
  CHECK(ft_get_focusmap_spread(&g_map, "a", 1750, 0, 15) == 0);
  /* blocks 0..20: 124 and -200 */
  CHECK(ft_get_focusmap_spread(&g_map, "a", 1750, 0, 20) == 324);
  CHECK(ft_get_focusmap_spread(&g_map, "a", 1750, 0, 40) == 400);
  CHECK(ft_get_focusmap_spread(&g_map, "b", 1750, 0, 40) == 0);
}

static void test_median(void) {
  int64_t median = 0;
  CHECK(parse("# focusmap 1\na 4000 1 100 1 20261101\n"
              "a 4000 2 300 1 20261101\nb 4000 7 500 1 20261101\n"
              "b 4000 8 9000 0 20261101\nb 3000 1 -9000 1 20261101\n") ==
        FT_FOCUSMAP_OK);
  /* all holders and blocks at the bucket, suspect ones out */
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 3);
  CHECK(median == 300);
  CHECK(ft_needs_focus_calibration(&g_map, 4000, 299.0, &median));
  CHECK(!ft_needs_focus_calibration(&g_map, 4000, 300.0, &median));
  /* an even count: the mean of the middle two */
  uint32_t changed;
  CHECK(merge("a 4000 3 1000 1 20261101\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 4 && median == 400);
  /* fewer than 3 cells: no warning, however far */
  CHECK(!ft_needs_focus_calibration(&g_map, 3000, 1.0, &median));
  CHECK(median == -9000);
  /* a negative median counts by its size */
  CHECK(parse("# focusmap 1\na 2000 1 -500 1 20261101\n"
              "a 2000 2 -600 1 20261101\na 2000 3 -700 1 20261101\n") ==
        FT_FOCUSMAP_OK);
  CHECK(ft_needs_focus_calibration(&g_map, 2000, 599.0, &median));
  CHECK(median == -600);
}

static void test_identify(void) {
  char id[FT_FOCUSMAP_HOLDER_MAX] = "x";
  /* no decoder yet: always unknown (the page's dropdown is used) */
  CHECK(ft_identify_holder(NULL, id) == -1);
  CHECK(id[0] == 0);
}

int main(void) {
  test_keys();
  test_parse_format();
  test_corrupt();
  test_merge();
  test_full();
  test_records();
  test_fill();
  test_spread();
  test_median();
  test_identify();
  return TEST_DONE();
}
