/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_focusmap: keys (bucket, block, holder type), the text format (pinned:
 * spec 2026-11-14 focus map, section 1; version 2 with the holder +
 * bucket records, spec 2026-11-16 focus trust), merge (all or none),
 * records, the planner, the version 1 migration, spread and the
 * calibration median. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_focusmap.h"
#include "test/ftest.h"

/* the version 3 header (spec 2026-11-25: the peaks lines) */
#define HEADER                                                  \
  "# focusmap 3\n"                                              \
  "# holder scale peaks offset/date/crops/miss/width/top ...\n" \
  "# holder scale offset offset conf date\n"                    \
  "# holder scale edge strips blocks mean_nm m2_nm2\n"          \
  "# holder scale block offset conf date [suspect]\n"

/* the spec's example, in key order */
static const char CANONICAL[] = HEADER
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
  CHECK(parse("# focusmap 2\r\n\n24x217 4000 20 -410 1 20261113 suspect\n"
              "# a note\n24x217 4000 13 -300 1 20261114\r\n"
              "24x217 4000 12 -350 3 20261114") == FT_FOCUSMAP_OK);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, CANONICAL) == 0);
  /* conf 0 is suspect: the word is written */
  CHECK(parse("# focusmap 2\nh 3000 2 15 0 20261101\n") == FT_FOCUSMAP_OK);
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
    "# focusmap 4\n",
    "# focusmap 1\n24x217 4000 x -350 3 20261114\n",
    "# focusmap 1\n24x217 4025 12 -350 3 20261114\n",
    "# focusmap 1\n24x217 4000 12 -350 3 20261314\n",
    "# focusmap 1\n24x217 4000 12 -350 3 20261114 maybe\n",
    "# focusmap 1\n24x217 4000 12 -\n",
    "# focusmap 1\n24x217 4000 12\n",
    "# focusmap 1\n24x217 4000 offset -350 3 20261114\n",
    "# focusmap 2\n24x217 4000 offset -350 3\n",
    "# focusmap 2\n24x217 4000 edge 1 2 3\n",
    "# focusmap 2\n24x217 4000 offset -\n",
    /* 19 and 20 digits: past int64 (no overflow, just bad) */
    "# focusmap 2\n24x217 4000 edge 1 2 3 9999999999999999999\n",
    "# focusmap 2\n24x217 4000 edge 1 2 3 99999999999999999999\n",
    /* one past FT_FOCUSMAP_M2_MAX */
    "# focusmap 2\n24x217 4000 edge 1 2 3 1000000000000000000\n",
    /* peaks: an entry short of a part, nine entries, a bad date */
    "# focusmap 3\n24x217 4000 peaks -785/20261124/5/370\n",
    ("# focusmap 3\n24x217 4000 peaks 1/20261124/2/0/0 1/20261124/2/0/0 "
     "1/20261124/2/0/0 1/20261124/2/0/0 1/20261124/2/0/0 1/20261124/2/0/0 "
     "1/20261124/2/0/0 1/20261124/2/0/0 1/20261124/2/0/0\n"),
    "# focusmap 3\n24x217 4000 peaks -785/20261324/5/370/0\n",
  };
  const char* why[] = {
    "focusmap: the first line is not # focusmap 3",
    "focusmap: version 4, this reads 1 to 3",
    "focusmap line 2: block: a whole number 0..999",
    "focusmap line 2: scale: a multiple of 50, 50..99950",
    "focusmap line 2: date: YYYYMMDD",
    "focusmap line 2: only suspect may follow the date",
    "focusmap line 2: a delete line in the file",
    ("focusmap line 2: a cell is: holder scale block offset conf date "
     "[suspect]"),
    "focusmap line 2: version 1 has cells only",
    "focusmap line 2: an offset is: holder scale offset offset conf date",
    ("focusmap line 2: an edge history is: holder scale edge strips blocks "
     "mean_nm m2_nm2"),
    "focusmap line 2: a delete line in the file",
    ("focusmap line 2: an edge history is: holder scale edge strips blocks "
     "mean_nm m2_nm2"),
    ("focusmap line 2: an edge history is: holder scale edge strips blocks "
     "mean_nm m2_nm2"),
    ("focusmap line 2: an edge history is: holder scale edge strips blocks "
     "mean_nm m2_nm2"),
    "focusmap line 2: a peaks entry is offset/date/crops/miss/width/top",
    "focusmap line 2: peaks: at most 8 entries",
    "focusmap line 2: a peaks entry is offset/date/crops/miss/width/top",
  };
  for(size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
    CHECK(ft_parse_focusmap(&g_map, bad[index], strlen(bad[index]), &error) ==
          FT_FOCUSMAP_BAD);
    /* a corrupt file is an empty map, whole */
    CHECK(g_map.count == 0);
    CHECK(strcmp(error.message, why[index]) == 0);
  }
  /* FT_FOCUSMAP_M2_MAX itself, 18 digits: read */
  const char* top = "# focusmap 2\n24x217 4000 edge 1 2 3 999999999999999999\n";
  CHECK(ft_parse_focusmap(&g_map, top, strlen(top), &error) == FT_FOCUSMAP_OK);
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
  /* holder + bucket lines: set, then each part deleted on its own */
  CHECK(merge("24x217 4000 offset -340 2 20261116\n"
              "24x217 4000 edge 5 40 31000 2000000\n",
              &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 2 && g_map.trust_count == 1);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(t != NULL && t->has_offset && t->offset == -340 && t->conf == 2);
  CHECK(t->edges.strips == 5 && t->edges.count == 40);
  CHECK_NEAR(t->edges.mean_um, 31.0, 1e-9);
  CHECK_NEAR(t->edges.m2, 2.0, 1e-9);
  CHECK(merge("24x217 4000 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_map.trust_count == 1);
  t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(!t->has_offset && t->edges.count == 40);
  /* the last part gone: the record too */
  CHECK(merge("24x217 4000 edge -\n24x217 4000 edge -\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_map.trust_count == 0);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 4000) == NULL);
}

static void test_full(void) {
  uint32_t changed;
  ft_focusmap_cell cell;
  ft_clear_focusmap(&g_map);
  for(int32_t index = 0; index < FT_FOCUSMAP_CELLS_MAX; index++) {
    CHECK(ft_record_focusmap_sweep(&g_map, "24x217", 50 * (1 + index / 100),
                                   index % 100, -index, 20261101,
                                   &cell) == FT_FOCUSMAP_OK);
  }
  CHECK(g_map.count == FT_FOCUSMAP_CELLS_MAX);
  CHECK(merge("24x217 50 0 7 1 20261102\nnew 50 0 1 1 20261102\n", &changed) ==
        FT_FOCUSMAP_FULL);
  /* nothing merged: 24x217 50 0 kept its offset */
  CHECK(ft_find_focusmap_cell(&g_map, "24x217", 50, 0)->offset == 0);
  /* replacing a cell when full: fine */
  CHECK(merge("24x217 50 0 7 1 20261102\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(ft_record_focusmap_sweep(&g_map, "24x217", 600, 0, 1, 20261102,
                                 &cell) == FT_FOCUSMAP_FULL);
  /* room for one: a new key twice in one body is one cell, not two */
  CHECK(merge("24x217 50 1 -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(g_map.count == FT_FOCUSMAP_CELLS_MAX - 1);
  CHECK(merge("new 50 0 1 1 20261102\nnew 50 0 2 1 20261102\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(g_map.count == FT_FOCUSMAP_CELLS_MAX);
  CHECK(ft_find_focusmap_cell(&g_map, "new", 50, 0)->offset == 2);
  /* two new keys for one place: full, nothing merged */
  CHECK(merge("24x217 50 2 -\n", &changed) == FT_FOCUSMAP_OK);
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

/* Only a holder type ft_holder knows is written; a map's other keys (an
 * old holder id) still read, plan and stay. */
static void test_unknown_holder(void) {
  ft_focusmap_cell cell;
  ft_focusmap_trust t;
  ft_edgeband e = {5, 10, 21.5, 3.25};
  int64_t centre = 0;
  CHECK(parse("# focusmap 2\n"
              "1 1750 offset -620 3 20261116\n"
              "1 1750 8 -620 3 20261116\n") == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 1 && g_map.count == 1);
  CHECK(ft_find_focusmap_trust(&g_map, "1", 1750)->offset == -620);
  CHECK(ft_plan_focusmap(&g_map, "1", 1750, true, &centre) == 3);
  CHECK(centre == -620);
  CHECK(ft_record_focusmap_offset(&g_map, "1", 1750, 0, 20261120, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_check(&g_map, "1", 1750, 0, 20261120, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_edges(&g_map, "1", 1750, &e, &t) == FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_sweep(&g_map, "1", 1750, 8, 0, 20261120, &cell) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_pass(&g_map, "1", 1750, 8, 20261120, &cell) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_mark_focusmap_suspect(&g_map, "1", 1750, 8, 20261120, &cell) ==
        FT_FOCUSMAP_BAD);
  /* refused: nothing changed */
  CHECK(ft_find_focusmap_trust(&g_map, "1", 1750)->conf == 3);
  CHECK(ft_find_focusmap_cell(&g_map, "1", 1750, 8)->conf == 3);
}

/* blocks 2, 10 (suspect), 20, 30, 40 at bucket 1750 and one at 3000 */
static const char BOW[] =
  "# focusmap 1\n"
  "a 1750 2 124 1 20261101\n"
  "a 1750 10 5000 0 20261101\n"
  "a 1750 20 -200 1 20261101\n"
  "a 1750 30 -100 1 20261101\n"
  "a 1750 40 200 1 20261101\n"
  "a 3000 25 9999 1 20261101\n";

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

static void test_block_median(void) {
  /* the median of holder's measured cells at bucket in blocks a..b:
   * suspect ones out; even counts: the middle two's mean toward zero */
  CHECK(parse("# focusmap 1\n"
              "h1 6300 3 -100 1 20261114\n"
              "h1 6300 4 -300 1 20261114\n"
              "h1 6300 5 -201 0 20261114 suspect\n"
              "h1 6300 6 -250 1 20261114\n"
              "h1 6300 7 -50 1 20261114\n"
              "h2 6300 4 999 1 20261114\n"
              "h1 3150 4 777 1 20261114\n") == FT_FOCUSMAP_OK);
  int64_t median = 0;
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 3, 6, &median) == 3);
  CHECK(median == -250);
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 3, 7, &median) == 4);
  CHECK(median == -175);
  /* none: untouched */
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 8, 9, &median) == 0);
  CHECK(median == -175);
  CHECK(ft_get_focusmap_block_median(&g_map, "h3", 6300, 3, 7, &median) == 0);
  CHECK(median == -175);
  /* 10 mm sweep blocks (gap 7) leave a frame 1-2 cells: one is itself,
   * two their mean toward zero (-201 is suspect: out) */
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 4, 5, &median) == 1);
  CHECK(median == -300);
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 6, 7, &median) == 2);
  CHECK(median == -150);
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 3, 4, &median) == 2);
  CHECK(median == -200);
  /* a single block; an odd pair's mean truncates toward zero */
  CHECK(ft_get_focusmap_block_median(&g_map, "h1", 6300, 7, 7, &median) == 1);
  CHECK(median == -50);
  CHECK(parse("# focusmap 1\nh 6300 0 -3 1 20261114\n"
              "h 6300 1 -4 1 20261114\n") == FT_FOCUSMAP_OK);
  CHECK(ft_get_focusmap_block_median(&g_map, "h", 6300, 0, 1, &median) == 2);
  CHECK(median == -3);
  /* last before first: none */
  CHECK(ft_get_focusmap_block_median(&g_map, "h", 6300, 1, 0, &median) == 0);
}

static void test_trust_format(void) {
  /* holder + bucket lines first (offset, then edge), then the cells */
  static const char TEXT[] = HEADER
    "24x217 4000 offset -350 3 20261116\n"
    "24x217 4000 edge 6 120 23000 1500000000\n"
    "24x217-b 1750 edge 1 4 18500 0\n"
    "24x217 6300 12 -350 3 20261114\n";
  CHECK(parse(TEXT) == FT_FOCUSMAP_OK);
  CHECK(g_map.count == 1 && g_map.trust_count == 2 && !g_map.is_migrated);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(t->has_offset && t->offset == -350 && t->conf == 3);
  CHECK(t->date == 20261116 && t->edges.strips == 6 && t->edges.count == 120);
  CHECK_NEAR(t->edges.mean_um, 23.0, 1e-9);
  CHECK_NEAR(t->edges.m2, 1500.0, 1e-9);
  t = ft_find_focusmap_trust(&g_map, "24x217-b", 1750);
  CHECK(!t->has_offset && t->edges.count == 4);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 1750) == NULL);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, TEXT) == 0);
  /* the record's lines on their own; none for a part it lacks */
  char line[FT_FOCUSMAP_LINE_MAX];
  CHECK(ft_format_focusmap_offset(t, line) == 0 && line[0] == 0);
  CHECK(ft_format_focusmap_edges(t, line) == strlen(line));
  CHECK(strcmp(line, "24x217-b 1750 edge 1 4 18500 0\n") == 0);
  /* the longest edge line fits a line */
  ft_focusmap_trust big;
  memset(&big, 0, sizeof big);
  memcpy(big.holder, "0123456789012345678901234567890", 31);
  big.bucket = 99950;
  big.edges.strips = FT_FOCUSMAP_STRIPS_MAX;
  big.edges.count = FT_FOCUSMAP_BLOCKS_MAX;
  big.edges.mean_um = 1e12;
  big.edges.m2 = 1e30;
  CHECK(ft_format_focusmap_edges(&big, line) < FT_FOCUSMAP_LINE_MAX);
  CHECK(strstr(line, " 999999999 999999999999999999\n") != NULL);
}

static void test_plan(void) {
  int64_t centre = 99;
  CHECK(parse("# focusmap 2\na 1750 offset -620 3 20261116\n"
              "b 1750 edge 6 40 20000 100\n") == FT_FOCUSMAP_OK);
  /* a known holder + bucket: its offset, no crops */
  CHECK(ft_plan_focusmap(&g_map, "a", 1750, false, &centre) == 0);
  CHECK(centre == -620);
  /* the peek switch on (the strip's first window): a 3-crop check around
   * it */
  CHECK(ft_plan_focusmap(&g_map, "a", 1750, true, &centre) == 3);
  CHECK(centre == -620);
  /* the bucket never measured, the holder at another: its nearest
   * bucket's offset, no crops; the peek on: a check around it */
  centre = 99;
  CHECK(ft_plan_focusmap(&g_map, "a", 2100, false, &centre) == 0);
  CHECK(centre == -620);
  centre = 99;
  CHECK(ft_plan_focusmap(&g_map, "a", 2100, true, &centre) == 3);
  CHECK(centre == -620);
  /* the holder never measured (an edge history alone is no offset): the
   * built-in curve (0), no crops; the peek on: the 5-crop sweep from 0 */
  centre = 99;
  CHECK(ft_plan_focusmap(&g_map, "b", 1750, false, &centre) == 0);
  CHECK(centre == 0);
  CHECK(ft_plan_focusmap(&g_map, "b", 1750, true, &centre) == 5);
  CHECK(centre == 0);
  CHECK(ft_plan_focusmap(&g_map, "c", 1750, false, &centre) == 0);
  CHECK(centre == 0);
  CHECK(ft_plan_focusmap(&g_map, "c", 1750, true, &centre) == 5);
  /* the nearest by |scale difference|; a tie: the lower scale (Sancho's
   * map of 2026-11-16: 1731 ppi in 1750, measured at 1500 .. 1700) */
  CHECK(parse("# focusmap 2\n1 1500 offset -961 1 20261115\n"
              "1 1650 offset -1200 1 20261115\n"
              "1 1700 offset -2472 1 20261115\n"
              "1 1800 offset -3000 1 20261115\n") == FT_FOCUSMAP_OK);
  CHECK(ft_plan_focusmap(&g_map, "1", 1750, false, &centre) == 0);
  CHECK(centre == -2472);
  CHECK(ft_plan_focusmap(&g_map, "1", 1850, false, &centre) == 0);
  CHECK(centre == -3000);
  CHECK(ft_plan_focusmap(&g_map, "1", 1600, false, &centre) == 0);
  CHECK(centre == -1200);
  CHECK(ft_plan_focusmap(&g_map, "1", 1550, true, &centre) == 3);
  CHECK(centre == -961);
  /* cells (archive mode's) are not an offset */
  CHECK(parse("# focusmap 2\na 1750 8 -620 3 20261116\n") == FT_FOCUSMAP_OK);
  CHECK(ft_plan_focusmap(&g_map, "a", 1750, false, &centre) == 0);
  CHECK(centre == 0);
  CHECK(ft_plan_focusmap(&g_map, "a", 1750, true, &centre) == 5);
}

static void test_trust_records(void) {
  ft_focusmap_trust t;
  char line[FT_FOCUSMAP_LINE_MAX];
  ft_clear_focusmap(&g_map);
  /* a check needs an offset stored */
  CHECK(ft_record_focusmap_check(&g_map, "24x217", 1750, -100, 20261116, &t) ==
        FT_FOCUSMAP_BAD);
  /* a sweep: conf 1 */
  CHECK(ft_record_focusmap_offset(&g_map, "24x217", 1750, -410, 20261116, &t) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_offset(&t, line);
  CHECK(strcmp(line, "24x217 1750 offset -410 1 20261116\n") == 0);
  /* a passed check: its peak the offset, conf + 1 */
  CHECK(ft_record_focusmap_check(&g_map, "24x217", 1750, -380, 20261117, &t) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_offset(&t, line);
  CHECK(strcmp(line, "24x217 1750 offset -380 2 20261117\n") == 0);
  /* the edge history beside it; a sweep keeps it */
  ft_edgeband e = {5, 10, 21.5, 3.25};
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &e, &t) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_edges(&t, line);
  CHECK(strcmp(line, "24x217 1750 edge 5 10 21500 3250000\n") == 0);
  CHECK(ft_record_focusmap_offset(&g_map, "24x217", 1750, 50, 20261118, &t) ==
        FT_FOCUSMAP_OK);
  CHECK(t.edges.count == 10 && t.conf == 1 && g_map.trust_count == 1);
  /* bad keys, dates, offsets */
  CHECK(ft_record_focusmap_offset(&g_map, "a b", 1750, 0, 20261116, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_offset(&g_map, "24x217", 1725, 0, 20261116, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_offset(&g_map, "24x217", 1750, 0, 20261132, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_offset(&g_map, "24x217", 1750, 1000000, 20261116,
                                  &t) == FT_FOCUSMAP_BAD);
  e.mean_um = NAN;
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &e, &t) ==
        FT_FOCUSMAP_BAD);
  /* full: no room for another holder + bucket */
  ft_clear_focusmap(&g_map);
  for(int32_t i = 0; i < FT_FOCUSMAP_TRUSTS_MAX; i++) {
    CHECK(ft_record_focusmap_offset(&g_map, "24x217", 50 * (i + 1), i, 20261116,
                                    &t) == FT_FOCUSMAP_OK);
  }
  CHECK(ft_record_focusmap_offset(&g_map, "24x217", 50 * 65, 0, 20261116, &t) ==
        FT_FOCUSMAP_FULL);
  uint32_t changed;
  CHECK(merge("i 50 offset 1 1 20261116\n", &changed) == FT_FOCUSMAP_FULL);
  CHECK(merge("24x217 50 offset 7 1 20261116\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 50)->offset == 7);
}

static void test_migrate(void) {
  /* version 1: each holder + bucket's measured cells -> their median,
   * conf 1, the latest date; suspect cells out; the cells kept */
  CHECK(parse("# focusmap 1\n"
              "a 1750 1 -300 2 20261101\n"
              "a 1750 8 -620 3 20261105\n"
              "a 1750 15 1600 1 20261103\n"
              "a 1750 20 9999 0 20261110\n"
              "a 2100 19 450 1 20261102\n"
              "a 2100 20 451 1 20261102\n"
              "b 1750 3 -5 0 20261101\n") == FT_FOCUSMAP_OK);
  CHECK(g_map.is_migrated && g_map.count == 7 && g_map.trust_count == 2);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "a", 1750);
  CHECK(t->has_offset && t->offset == -300 && t->conf == 1);
  CHECK(t->date == 20261105);
  /* an even count: the middle two's mean toward zero */
  t = ft_find_focusmap_trust(&g_map, "a", 2100);
  CHECK(t->offset == 450 && t->date == 20261102);
  /* suspect cells only: nothing to migrate */
  CHECK(ft_find_focusmap_trust(&g_map, "b", 1750) == NULL);
  /* written back as version 2 */
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  static const char START[] = HEADER
    "a 1750 offset -300 1 20261105\n"
    "a 2100 offset 450 1 20261102\n"
    "a 1750 1 -300 2 20261101\n";
  CHECK(strncmp(g_text, START, strlen(START)) == 0);
  /* read again: version 2, nothing migrated, the same map */
  char again[FT_FOCUSMAP_TEXT_MAX];
  memcpy(again, g_text, strlen(g_text) + 1);
  CHECK(parse(again) == FT_FOCUSMAP_OK && !g_map.is_migrated);
  CHECK(g_map.trust_count == 2 && g_map.count == 7);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, again) == 0);
}

static void test_identify(void) {
  char id[FT_FOCUSMAP_HOLDER_MAX] = "x";
  /* no decoder yet: always unknown (the page's dropdown is used) */
  CHECK(ft_identify_holder(NULL, id) == -1);
  CHECK(id[0] == 0);
}

/* the focus search's history (spec 2026-11-25 rule 6), rule 2's base,
 * the width and rule 9 */
static void test_peaks(void) {
  ft_focusmap_trust written;
  char line[FT_FOCUSMAP_PEAKS_LINE_MAX];
  ft_err error;
  uint32_t changed;
  /* a peaks line round trip; the offset is their median */
  const char* text = HEADER
    "24x217 6300 peaks -785/20261124/5/370/312/66000 -700/20261125/2/40/0/0\n";
  CHECK(parse(text) == FT_FOCUSMAP_OK);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 6300);
  CHECK(t != NULL && t->peak_count == 2);
  CHECK(t->peaks[0].offset == -785 && t->peaks[0].crops == 5);
  CHECK(t->peaks[0].miss == 370 && t->peaks[0].width_milli == 312);
  CHECK(t->has_offset && t->offset == -742 && t->conf == 2);
  CHECK(t->date == 20261125);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, text) == 0);

  /* an old offset line: the oldest peak once a result comes */
  CHECK(parse(HEADER "24x217 2450 offset 770 2 20261121\n") == FT_FOCUSMAP_OK);
  ft_focusmap_peak peak = {816, 20261125, 2, 46, 550, 81000};
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 2450, &peak, &written) ==
        FT_FOCUSMAP_OK);
  CHECK(written.peak_count == 2 && written.peaks[0].offset == 770);
  CHECK(written.peaks[0].crops == 0 && written.offset == 793);
  CHECK(ft_format_focusmap_peaks(&written, line) > 0);
  CHECK(strcmp(line,
               "24x217 2450 peaks 770/20261121/0/0/0/0 "
               "816/20261125/2/46/550/81000\n") == 0);
  /* the newest eight kept */
  for(int i = 0; i < 9; i++) {
    ft_focusmap_peak p = {100 * i, 20261126, 3, 10, 0, 0};
    CHECK(ft_record_focusmap_peak(&g_map, "24x217", 2450, &p, &written) ==
          FT_FOCUSMAP_OK);
  }
  CHECK(written.peak_count == FT_FOCUSMAP_PEAKS_MAX);
  CHECK(written.peaks[0].offset == 100 && written.peaks[7].offset == 800);
  CHECK(written.offset == 450);
  /* a bad holder, bounds */
  ft_focusmap_peak bad = {0, 20261125, 100, 0, 0, 0};
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 2450, &bad, &written) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_peak(&g_map, "nope", 2450, &peak, &written) ==
        FT_FOCUSMAP_BAD);
  /* a PUT of a peaks line, and its delete */
  const char* put = "24x217 3150 peaks -1155/20261117/7/1900/0\n";
  CHECK(ft_merge_focusmap(&g_map, put, strlen(put), &changed, &error) ==
        FT_FOCUSMAP_OK);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 3150)->offset == -1155);
  const char* drop = "24x217 3150 peaks -\n";
  CHECK(ft_merge_focusmap(&g_map, drop, strlen(drop), &changed, &error) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 1 && ft_find_focusmap_trust(&g_map, "24x217", 3150) == NULL);

  /* rule 2's base: own, between (by scale), nearest, the curve */
  CHECK(parse(HEADER
              "24x217 2000 offset 1000 1 20261120\n"
              "24x217 3000 peaks -1000/20261120/2/0/0\n") == FT_FOCUSMAP_OK);
  int64_t base;
  CHECK(ft_get_focusmap_base(&g_map, "24x217", 3000, &base) ==
          FT_FOCUSMAP_BASE_OWN &&
        base == -1000);
  CHECK(ft_get_focusmap_base(&g_map, "24x217", 2250, &base) ==
          FT_FOCUSMAP_BASE_BETWEEN &&
        base == 500);
  CHECK(ft_get_focusmap_base(&g_map, "24x217", 6300, &base) ==
          FT_FOCUSMAP_BASE_NEAREST &&
        base == -1000);
  CHECK(ft_get_focusmap_base(&g_map, "24x217", 1500, &base) ==
          FT_FOCUSMAP_BASE_NEAREST &&
        base == 1000);
  CHECK(ft_get_focusmap_base(&g_map, "6x6", 3000, &base) ==
          FT_FOCUSMAP_BASE_CURVE &&
        base == 0);

  /* the typical in-focus score: the median of the scores there; an
   * entry of five parts (before the score) reads as none */
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/0/60000 "
                     "2/20261121/2/0/0 3/20261122/3/0/0/80000 "
                     "4/20261122/3/0/0/70000\n") == FT_FOCUSMAP_OK);
  CHECK(fabs(ft_get_focusmap_typical(&g_map, "24x217", 6300) - 0.07) < 1e-9);
  /* none at 3000: the nearest bucket's (6300's); another holder: none */
  CHECK(fabs(ft_get_focusmap_typical(&g_map, "24x217", 3000) - 0.07) < 1e-9);
  CHECK(ft_get_focusmap_typical(&g_map, "6x6", 3000) == 0);
  /* a seventh part, a trailing slash: no entry */
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/0/60000/9\n") ==
        FT_FOCUSMAP_BAD);
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/0/\n") ==
        FT_FOCUSMAP_BAD);
  /* the width: the median of the measured ratios */
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/300 2/20261121/2/0/0 "
                     "3/20261122/3/0/500\n") == FT_FOCUSMAP_OK);
  CHECK(fabs(ft_get_focusmap_width(&g_map, "24x217", 6300) - 0.4) < 1e-9);
  CHECK(ft_get_focusmap_width(&g_map, "24x217", 3000) == 0);

  /* rule 9: under 8 searched results never; then the 90th percentile of
   * the newest 20 misses against DOF95 / 4 */
  CHECK(parse(HEADER "24x217 1500 peaks 0/20261101/2/100/0 0/20261102/2/100/0 "
                     "0/20261103/2/100/0 0/20261104/2/100/0 "
                     "0/20261105/2/100/0 0/20261106/2/100/0 "
                     "0/20261107/2/100/0\n") == FT_FOCUSMAP_OK);
  CHECK(ft_can_skip_focus_crops(&g_map, "24x217", 5000) == false);
  CHECK(parse(HEADER
              "24x217 1500 peaks 0/20261101/2/100/0 0/20261102/2/100/0 "
              "0/20261103/2/100/0 0/20261104/2/100/0 "
              "0/20261105/2/100/0 0/20261106/2/100/0 "
              "0/20261107/2/100/0 0/20261108/0/9999/0\n"
              "24x217 6300 peaks 0/20261109/2/900/0\n") == FT_FOCUSMAP_OK);
  /* eight searched (the crops-0 one is not): one miss of 900 is the 90th
   * percentile of eight */
  CHECK(ft_can_skip_focus_crops(&g_map, "24x217", 4000) == true);
  CHECK(ft_can_skip_focus_crops(&g_map, "24x217", 3000) == false);
}

int main(void) {
  test_peaks();
  test_keys();
  test_parse_format();
  test_corrupt();
  test_merge();
  test_full();
  test_records();
  test_unknown_holder();
  test_trust_format();
  test_plan();
  test_trust_records();
  test_migrate();
  test_spread();
  test_median();
  test_block_median();
  test_identify();
  return TEST_DONE();
}
