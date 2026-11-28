/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_focusmap: keys (bucket, holder type), the text format (pinned:
 * version 3 with the peaks lines, spec 2026-11-25 focus search; version
 * 2 read; old cell lines read and dropped, spec 2026-11-24 library
 * folder), merge (all or none), records, the planner and the
 * calibration median. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_focusmap.h"
#include "test/ftest.h"

/* the version 3 header (spec 2026-11-25: the peaks lines) */
#define HEADER                                                  \
  "# focusmap 3\n"                                              \
  "# holder scale peaks offset/date/crops/miss/width/top ...\n" \
  "# holder scale offset offset conf date\n"                    \
  "# holder scale edge strips blocks mean_nm m2_nm2\n"

/* each kind of record, in key order */
static const char CANONICAL[] = HEADER
  "24x217 4000 offset -350 3 20261116\n"
  "24x217 4000 edge 6 120 23000 1500000000\n"
  "24x217 6300 peaks -785/20261124/5/370/312/66000\n";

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
  CHECK(g_map.trust_count == 2);
  CHECK(strcmp(g_map.trusts[0].holder, "24x217") == 0);
  CHECK(g_map.trusts[0].bucket == 4000 && g_map.trusts[1].bucket == 6300);
  /* round trip: the canonical text back byte for byte */
  size_t length = ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(length == strlen(CANONICAL));
  CHECK(strcmp(g_text, CANONICAL) == 0);
  /* a piece at a time (the header, then each record): the same text */
  char piece[FT_FOCUSMAP_PIECE_MAX];
  size_t joined = 0;
  for(uint32_t index = 0; index <= g_map.trust_count; index++) {
    size_t n = ft_format_focusmap_piece(&g_map, index, piece);
    CHECK(n < FT_FOCUSMAP_PIECE_MAX && strlen(piece) == n);
    CHECK(memcmp(g_text + joined, piece, n) == 0);
    joined += n;
  }
  CHECK(joined == length);
  CHECK(ft_format_focusmap_piece(&g_map, g_map.trust_count + 1, piece) == 0 &&
        piece[0] == 0);
  /* out of order, comments, blank lines, \r and an old cell line
   * (dropped): the same map */
  CHECK(parse("# focusmap 3\r\n\n"
              "24x217 6300 peaks -785/20261124/5/370/312/66000\n"
              "# a note\n24x217 4000 edge 6 120 23000 1500000000\r\n"
              "24x217 4000 12 -410 1 20261113 suspect\n"
              "24x217 4000 offset -350 3 20261116") == FT_FOCUSMAP_OK);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, CANONICAL) == 0);
  /* nothing at all: an empty map */
  CHECK(ft_parse_focusmap(&g_map, "", 0, NULL) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 0);
  /* cut short: the length it needs, the text NUL-terminated */
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  char small[20];
  CHECK(ft_format_focusmap(&g_map, small, sizeof small) == strlen(CANONICAL));
  CHECK(strlen(small) == sizeof small - 1);
}

/* a version 2 file as Sancho kept it (the box's, 2026-11-28): offsets,
 * edge histories and the cells the version 1 migration left. It reads
 * whole; the cells go; written back as version 3 without them. */
static void test_old_cells(void) {
  CHECK(parse("# focusmap 2\n"
              "# holder scale offset offset conf date\n"
              "# holder scale edge strips blocks mean_nm m2_nm2\n"
              "# holder scale block offset conf date [suspect]\n"
              "24x217 1500 offset -1716 1 20261115\n"
              "24x217 1700 offset 97 1 20261114\n"
              "24x217 1750 offset -2437 1 20261116\n"
              "24x217 1750 edge 2 9 66410 767292473\n"
              "24x217 1500 7 -2472 1 20261115\n"
              "24x217 1700 10 -819 1 20261114\n"
              "24x217 1700 29 -19 1 20261114 suspect\n") == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 3);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 1700);
  CHECK(t != NULL && t->has_offset && t->offset == 97 && t->peak_count == 0);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, HEADER "24x217 1500 offset -1716 1 20261115\n"
                              "24x217 1700 offset 97 1 20261114\n"
                              "24x217 1750 offset -2437 1 20261116\n"
                              "24x217 1750 edge 2 9 66410 767292473\n") == 0);
}

static void test_corrupt(void) {
  ft_err error;
  const char* bad[] = {
    "24x217 4000 offset -350 3 20261114\n",
    "# focusmap 4\n",
    /* version 1 (cells only) is no longer read */
    "# focusmap 1\n24x217 4000 12 -350 3 20261114\n",
    "# focusmap 2\n24x217 4025 offset -350 3 20261114\n",
    "# focusmap 2\na/b 4000 offset -350 3 20261114\n",
    "# focusmap 2\n24x217 4000 x -350 3 20261114\n",
    "# focusmap 2\n24x217 4000 offset\n",
    "# focusmap 2\n24x217 4000 offset -350 3 20261314\n",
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
    "focusmap: version 4, this reads 2 to 3",
    "focusmap: version 1, this reads 2 to 3",
    "focusmap line 2: scale: a multiple of 50, 50..99950",
    "focusmap line 2: holder: 1..31 of A-Z a-z 0-9 . _ -",
    "focusmap line 2: the third word is peaks, offset or edge",
    "focusmap line 2: a line is: holder scale peaks|offset|edge ...",
    "focusmap line 2: date: YYYYMMDD",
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
  CHECK(sizeof bad / sizeof bad[0] == sizeof why / sizeof why[0]);
  for(size_t index = 0; index < sizeof bad / sizeof bad[0]; index++) {
    CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
    CHECK(ft_parse_focusmap(&g_map, bad[index], strlen(bad[index]), &error) ==
          FT_FOCUSMAP_BAD);
    /* a corrupt file is an empty map, whole */
    CHECK(g_map.trust_count == 0);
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
  ft_clear_focusmap(&g_map);
  /* holder + bucket lines: set, then each part deleted on its own; '#'
   * lines are comments in a PUT */
  CHECK(merge("# focusmap 3\n24x217 4000 offset -340 2 20261116\n"
              "24x217 4000 edge 5 40 31000 2000000\n",
              &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 2 && g_map.trust_count == 1);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(t != NULL && t->has_offset && t->offset == -340 && t->conf == 2);
  CHECK(t->edges.strips == 5 && t->edges.count == 40);
  CHECK_NEAR(t->edges.mean_um, 31.0, 1e-9);
  CHECK_NEAR(t->edges.m2, 2.0, 1e-9);
  /* a bad line: nothing merged, the reason names the line */
  const char* two = "24x217 4000 offset -1 1 20261117\nbad\n";
  CHECK(ft_merge_focusmap(&g_map, two, strlen(two), &changed, &error) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(error.message,
               "focusmap line 2: a line is: holder scale peaks|offset|edge "
               "...") == 0);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 4000)->offset == -340);
  /* a cell, or a cell's delete: refused, nothing merged */
  const char* cell = "24x217 4000 offset -1 1 20261117\n24x217 4000 12 -\n";
  CHECK(ft_merge_focusmap(&g_map, cell, strlen(cell), &changed, &error) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(error.message, "focusmap line 2: the map keeps no cells") == 0);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 4000)->offset == -340);
  /* deleting what is not there: fine, nothing changed */
  CHECK(merge("x 4000 offset -\n", &changed) == FT_FOCUSMAP_OK && changed == 0);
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
  char line[FT_FOCUSMAP_LINE_MAX];
  /* full: 24x217 at buckets 50, 100, ..., one offset each */
  ft_clear_focusmap(&g_map);
  for(int32_t index = 0; index < FT_FOCUSMAP_TRUSTS_MAX; index++) {
    snprintf(line, sizeof line, "24x217 %d offset %d 1 20261101\n",
             50 * (index + 1), -index);
    CHECK(merge(line, &changed) == FT_FOCUSMAP_OK);
  }
  CHECK(g_map.trust_count == FT_FOCUSMAP_TRUSTS_MAX);
  CHECK(merge("24x217 50 offset 7 1 20261102\nnew 50 offset 1 1 20261102\n",
              &changed) == FT_FOCUSMAP_FULL);
  /* nothing merged: 24x217 50 kept its offset */
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 50)->offset == 0);
  /* replacing a record when full: fine */
  CHECK(merge("24x217 50 offset 7 1 20261102\n", &changed) == FT_FOCUSMAP_OK);
  /* room for one: a new key twice in one body is one record, not two */
  CHECK(merge("24x217 100 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == FT_FOCUSMAP_TRUSTS_MAX - 1);
  CHECK(merge("new 50 offset 1 1 20261102\nnew 50 edge 1 2 3 4\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == FT_FOCUSMAP_TRUSTS_MAX);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "new", 50);
  CHECK(t != NULL && t->offset == 1 && t->edges.count == 2);
  /* two new keys for one place: full, nothing merged */
  CHECK(merge("24x217 150 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(merge("a 50 offset 1 1 20261102\nb 50 offset 1 1 20261102\n"
              "a 50 edge 1 2 3 4\n",
              &changed) == FT_FOCUSMAP_FULL);
  CHECK(ft_find_focusmap_trust(&g_map, "a", 50) == NULL);
}

/* Only a holder type ft_holder knows is written; a map's other keys (an
 * old holder id) still read, plan and stay. */
static void test_unknown_holder(void) {
  ft_focusmap_trust t;
  ft_edgeband e = {5, 10, 21.5, 3.25};
  ft_focusmap_peak p = {0, 20261120, 2, 0, 0, 0};
  CHECK(parse("# focusmap 2\n"
              "1 1750 offset -620 3 20261116\n"
              "1 1750 8 -620 3 20261116\n") == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 1);
  CHECK(ft_find_focusmap_trust(&g_map, "1", 1750)->offset == -620);
  CHECK(ft_record_focusmap_peak(&g_map, "1", 1750, &p, &t) == FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_edges(&g_map, "1", 1750, &e, &t) == FT_FOCUSMAP_BAD);
  /* refused: nothing changed */
  CHECK(ft_find_focusmap_trust(&g_map, "1", 1750)->conf == 3);
}

/* rule (b): every focus measured at the bucket, all holders: each peak,
 * an offset line without peaks as one; old cells never count */
static void test_median(void) {
  int64_t median = 0;
  CHECK(parse(HEADER "a 4000 peaks 100/20261101/2/0/0 300/20261102/2/0/0\n"
                     "b 3000 peaks -9000/20261101/2/0/0\n"
                     "b 4000 offset 500 4 20261101\n"
                     "b 4000 7 9000 1 20261101\n") == FT_FOCUSMAP_OK);
  /* a's two peaks (its offset is theirs: not counted again) and b's
   * offset line */
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 3);
  CHECK(median == 300);
  CHECK(ft_needs_focus_calibration(&g_map, 4000, 299.0, &median));
  CHECK(!ft_needs_focus_calibration(&g_map, 4000, 300.0, &median));
  /* an even count: the mean of the middle two */
  uint32_t changed;
  CHECK(merge("c 4000 peaks 1000/20261101/2/0/0\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 4 && median == 400);
  /* fewer than 3: no warning, however far */
  CHECK(!ft_needs_focus_calibration(&g_map, 3000, 1.0, &median));
  CHECK(median == -9000);
  /* nothing measured: 0, no warning */
  CHECK(ft_get_focusmap_median(&g_map, 2000, &median) == 0);
  CHECK(!ft_needs_focus_calibration(&g_map, 2000, 1.0, &median));
  CHECK(median == 0);
  /* a negative median counts by its size */
  CHECK(parse(HEADER "a 2000 peaks -500/20261101/2/0/0 -600/20261101/2/0/0 "
                     "-700/20261101/2/0/0\n") == FT_FOCUSMAP_OK);
  CHECK(ft_needs_focus_calibration(&g_map, 2000, 599.0, &median));
  CHECK(median == -600);
}

static void test_trust_format(void) {
  /* per holder + bucket: the peaks line, the offset line, the edge line */
  static const char TEXT[] = HEADER
    "24x217 4000 offset -350 3 20261116\n"
    "24x217 4000 edge 6 120 23000 1500000000\n"
    "24x217-b 1750 edge 1 4 18500 0\n";
  CHECK(parse(TEXT) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 2);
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

static void test_trust_records(void) {
  ft_focusmap_trust t;
  char line[FT_FOCUSMAP_LINE_MAX];
  ft_focusmap_peak p = {-410, 20261116, 2, 0, 0, 0};
  ft_clear_focusmap(&g_map);
  /* the edge history beside a search's result; a result keeps it */
  ft_edgeband e = {5, 10, 21.5, 3.25};
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &e, &t) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_edges(&t, line);
  CHECK(strcmp(line, "24x217 1750 edge 5 10 21500 3250000\n") == 0);
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1750, &p, &t) ==
        FT_FOCUSMAP_OK);
  CHECK(t.edges.count == 10 && t.offset == -410 && g_map.trust_count == 1);
  /* bad keys, dates, offsets */
  CHECK(ft_record_focusmap_peak(&g_map, "a b", 1750, &p, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1725, &p, &t) ==
        FT_FOCUSMAP_BAD);
  p.date = 20261132;
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1750, &p, &t) ==
        FT_FOCUSMAP_BAD);
  p.date = 20261116;
  p.offset = 1000000;
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1750, &p, &t) ==
        FT_FOCUSMAP_BAD);
  e.mean_um = NAN;
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &e, &t) ==
        FT_FOCUSMAP_BAD);
  /* full: no room for another holder + bucket */
  ft_clear_focusmap(&g_map);
  for(int32_t i = 0; i < FT_FOCUSMAP_TRUSTS_MAX; i++) {
    p.offset = i;
    CHECK(ft_record_focusmap_peak(&g_map, "24x217", 50 * (i + 1), &p, &t) ==
          FT_FOCUSMAP_OK);
  }
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 50 * 65, &p, &t) ==
        FT_FOCUSMAP_FULL);
  uint32_t changed;
  CHECK(merge("i 50 offset 1 1 20261116\n", &changed) == FT_FOCUSMAP_FULL);
  CHECK(merge("24x217 50 offset 7 1 20261116\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 50)->offset == 7);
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
  test_old_cells();
  test_corrupt();
  test_merge();
  test_full();
  test_unknown_holder();
  test_trust_format();
  test_trust_records();
  test_median();
  return TEST_DONE();
}
