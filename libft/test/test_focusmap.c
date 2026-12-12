/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ft_focusmap.h"
#include "test/ftest.h"

#define HEADER                                                  \
  "# focusmap 3\n"                                              \
  "# holder scale peaks offset/date/crops/miss/width/top ...\n" \
  "# holder scale offset offset conf date\n"                    \
  "# holder scale edge strips blocks mean_nm m2_nm2\n"

static const char CANONICAL[] = HEADER
  "24x217 4000 offset -350 3 20261116\n"
  "24x217 4000 edge 6 120 23000 1500000000\n"
  "24x217 6300 peaks -785/20261124/5/370/312/66000\n";

static ft_focusmap g_map;
static char g_text[FT_FOCUSMAP_TEXT_BYTES];

static ft_focusmap_result parse(const char* text) {
  ft_err error;
  error.message[0] = 0;
  return ft_parse_focusmap(&g_map, text, strlen(text), &error);
}

static ft_focusmap_result merge(const char* text, uint32_t* changed) {
  ft_err error;
  return ft_merge_focusmap(&g_map, text, strlen(text), changed, &error);
}

static void test_bucket_is_the_nearest_50_of_ppi_times_bin(void) {
  CHECK(ft_get_focusmap_bucket(1724.9, 1) == 1700);
  CHECK(ft_get_focusmap_bucket(1725.0, 1) == 1750);
  CHECK(ft_get_focusmap_bucket(525.0, 12) == 6300);
  CHECK(ft_get_focusmap_bucket(1729.0, 1) == 1750);
  CHECK(ft_get_focusmap_bucket(2117.0, 1) == 2100);
}

static void test_bucket_does_not_clamp_to_the_lowest_scale(void) {
  CHECK(ft_get_focusmap_bucket(1220.0, 1) == 1200);
}

static void test_holder_key_is_1_to_31_of_alnum_dot_underscore_dash(void) {
  CHECK(ft_is_focusmap_holder("24x217"));
  CHECK(ft_is_focusmap_holder("a.b_c-D9"));
  CHECK(ft_is_focusmap_holder("0123456789012345678901234567890"));
  CHECK(!ft_is_focusmap_holder("01234567890123456789012345678901"));
  CHECK(!ft_is_focusmap_holder(""));
  CHECK(!ft_is_focusmap_holder("a b"));
  CHECK(!ft_is_focusmap_holder("x/y"));
  CHECK(!ft_is_focusmap_holder(NULL));
}

static void test_canonical_text_round_trips_byte_for_byte(void) {
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 2);
  CHECK(strcmp(g_map.trusts[0].holder, "24x217") == 0);
  CHECK(g_map.trusts[0].bucket == 4000 && g_map.trusts[1].bucket == 6300);
  size_t length = ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(length == strlen(CANONICAL));
  CHECK(strcmp(g_text, CANONICAL) == 0);
}

static void test_pieces_join_to_the_whole_text(void) {
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  size_t length = ft_format_focusmap(&g_map, g_text, sizeof g_text);
  char piece[FT_FOCUSMAP_PIECE_BYTES];
  size_t joined = 0;
  for(uint32_t index = 0; index <= g_map.trust_count; index++) {
    size_t n = ft_format_focusmap_piece(&g_map, index, piece);
    CHECK(n < FT_FOCUSMAP_PIECE_BYTES && strlen(piece) == n);
    CHECK(memcmp(g_text + joined, piece, n) == 0);
    joined += n;
  }
  CHECK(joined == length);
  CHECK(ft_format_focusmap_piece(&g_map, g_map.trust_count + 1, piece) == 0 &&
        piece[0] == 0);
}

static void test_order_comments_blank_lines_cr_and_cells_leave_the_map(void) {
  CHECK(parse("# focusmap 3\r\n\n"
              "24x217 6300 peaks -785/20261124/5/370/312/66000\n"
              "# a note\n24x217 4000 edge 6 120 23000 1500000000\r\n"
              "24x217 4000 12 -410 1 20261113 suspect\n"
              "24x217 4000 offset -350 3 20261116") == FT_FOCUSMAP_OK);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, CANONICAL) == 0);
}

static void test_parse_keeps_the_later_of_a_repeated_key(void) {
  CHECK(parse(HEADER "a 4000 offset 1 1 20261101\n"
                     "a 4000 offset 2 1 20261101\n") == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 1);
  CHECK(ft_find_focusmap_trust(&g_map, "a", 4000)->offset_steps == 2);
}

static void test_empty_text_is_an_empty_map(void) {
  CHECK(ft_parse_focusmap(&g_map, "", 0, NULL) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 0);
}

static void test_format_cut_short_returns_the_length_it_needs(void) {
  CHECK(parse(CANONICAL) == FT_FOCUSMAP_OK);
  char small[20];
  CHECK(ft_format_focusmap(&g_map, small, sizeof small) == strlen(CANONICAL));
  CHECK(strlen(small) == sizeof small - 1);
}

static void test_version_2_file_reads_whole_and_drops_its_cells(void) {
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
  CHECK(
    t != NULL && t->has_offset && t->offset_steps == 97 && t->peak_count == 0);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, HEADER "24x217 1500 offset -1716 1 20261115\n"
                              "24x217 1700 offset 97 1 20261114\n"
                              "24x217 1750 offset -2437 1 20261116\n"
                              "24x217 1750 edge 2 9 66410 767292473\n") == 0);
}

static void test_corrupt_file_is_an_empty_map_with_the_line_named(void) {
  ft_err error;
  const char* bad[] = {
    "24x217 4000 offset -350 3 20261114\n",
    "# focusmap 4\n",
    "# focusmap 1\n24x217 4000 12 -350 3 20261114\n",
    "# focusmap 2\n24x217 4025 offset -350 3 20261114\n",
    "# focusmap 2\na/b 4000 offset -350 3 20261114\n",
    "# focusmap 2\n24x217 4000 x -350 3 20261114\n",
    "# focusmap 2\n24x217 4000 offset\n",
    "# focusmap 2\n24x217 4000 offset -350 3 20261314\n",
    "# focusmap 2\n24x217 4000 offset -350 3\n",
    "# focusmap 2\n24x217 4000 edge 1 2 3\n",
    "# focusmap 2\n24x217 4000 offset -\n",
    "# focusmap 2\n24x217 4000 edge 1 2 3 9999999999999999999\n",
    "# focusmap 2\n24x217 4000 edge 1 2 3 99999999999999999999\n",
    "# focusmap 2\n24x217 4000 edge 1 2 3 1000000000000000000\n",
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
    CHECK(g_map.trust_count == 0);
    CHECK(strcmp(error.message, why[index]) == 0);
  }
}

static void test_m2_at_its_18_digit_maximum_is_read(void) {
  ft_err error;
  const char* top = "# focusmap 2\n24x217 4000 edge 1 2 3 999999999999999999\n";
  CHECK(ft_parse_focusmap(&g_map, top, strlen(top), &error) == FT_FOCUSMAP_OK);
}

static void merge_offset_and_edges_at_24x217_4000(void) {
  uint32_t changed = 99;
  ft_clear_focusmap(&g_map);
  CHECK(merge("# focusmap 3\n24x217 4000 offset -340 2 20261116\n"
              "24x217 4000 edge 5 40 31000 2000000\n",
              &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 2 && g_map.trust_count == 1);
}

static void test_merge_sets_parts_and_skips_comment_lines(void) {
  merge_offset_and_edges_at_24x217_4000();
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(t != NULL && t->has_offset && t->offset_steps == -340 && t->conf == 2);
  CHECK(t->edges.strip_count == 5 && t->edges.block_count == 40);
  CHECK_NEAR(t->edges.mean_um, 31.0, 1e-9);
  CHECK_NEAR(t->edges.sum_of_squared_deviations_um2, 2.0, 1e-9);
}

static void test_merge_with_a_bad_line_changes_nothing(void) {
  uint32_t changed;
  ft_err error;
  merge_offset_and_edges_at_24x217_4000();
  const char* two = "24x217 4000 offset -1 1 20261117\nbad\n";
  CHECK(ft_merge_focusmap(&g_map, two, strlen(two), &changed, &error) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(error.message,
               "focusmap line 2: a line is: holder scale peaks|offset|edge "
               "...") == 0);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 4000)->offset_steps == -340);
}

static void test_merge_refuses_an_edge_history_of_nothing(void) {
  uint32_t changed = 99;
  ft_err error;
  ft_clear_focusmap(&g_map);
  const char* empty = "24x217 4000 edge 0 0 0 0\n";
  CHECK(ft_merge_focusmap(&g_map, empty, strlen(empty), &changed, &error) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(error.message,
               "focusmap line 1: an edge history has a strip or a block") == 0);
  CHECK(g_map.trust_count == 0 && changed == 0);
}

static void test_merge_refuses_cells_and_changes_nothing(void) {
  uint32_t changed;
  ft_err error;
  merge_offset_and_edges_at_24x217_4000();
  const char* cell = "24x217 4000 offset -1 1 20261117\n24x217 4000 12 -\n";
  CHECK(ft_merge_focusmap(&g_map, cell, strlen(cell), &changed, &error) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(error.message, "focusmap line 2: the map keeps no cells") == 0);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 4000)->offset_steps == -340);
}

static void test_deleting_what_is_not_there_changes_nothing(void) {
  uint32_t changed;
  merge_offset_and_edges_at_24x217_4000();
  CHECK(merge("x 4000 offset -\n", &changed) == FT_FOCUSMAP_OK && changed == 0);
}

static void test_deleting_one_part_keeps_the_other(void) {
  uint32_t changed;
  merge_offset_and_edges_at_24x217_4000();
  CHECK(merge("24x217 4000 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_map.trust_count == 1);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(!t->has_offset && t->edges.block_count == 40);
}

static void test_record_goes_with_its_last_part(void) {
  uint32_t changed;
  merge_offset_and_edges_at_24x217_4000();
  CHECK(merge("24x217 4000 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(merge("24x217 4000 edge -\n24x217 4000 edge -\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_map.trust_count == 0);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 4000) == NULL);
}

static void test_deleting_the_offset_deletes_the_peaks(void) {
  uint32_t changed;
  CHECK(parse(HEADER "24x217 3150 peaks -1155/20261117/7/1900/0\n") ==
        FT_FOCUSMAP_OK);
  CHECK(merge("24x217 3150 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(changed == 1 && ft_find_focusmap_trust(&g_map, "24x217", 3150) == NULL);
}

static void fill_with_one_offset_per_bucket(void) {
  uint32_t changed;
  char line[FT_FOCUSMAP_LINE_BYTES];
  ft_clear_focusmap(&g_map);
  for(int32_t index = 0; index < FT_FOCUSMAP_TRUSTS_MAX; index++) {
    snprintf(line, sizeof line, "24x217 %d offset %d 1 20261101\n",
             50 * (index + 1), -index);
    CHECK(merge(line, &changed) == FT_FOCUSMAP_OK);
  }
  CHECK(g_map.trust_count == FT_FOCUSMAP_TRUSTS_MAX);
}

static void test_merge_into_a_full_map_is_full_and_changes_nothing(void) {
  uint32_t changed;
  fill_with_one_offset_per_bucket();
  CHECK(merge("24x217 50 offset 7 1 20261102\nnew 50 offset 1 1 20261102\n",
              &changed) == FT_FOCUSMAP_FULL);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 50)->offset_steps == 0);
}

static void test_replacing_a_record_in_a_full_map_is_fine(void) {
  uint32_t changed;
  fill_with_one_offset_per_bucket();
  CHECK(merge("24x217 50 offset 7 1 20261102\n", &changed) == FT_FOCUSMAP_OK);
}

static void test_merge_counts_new_keys_before_its_deletes(void) {
  uint32_t changed;
  fill_with_one_offset_per_bucket();
  CHECK(merge("24x217 50 offset -\nnew 50 offset 1 1 20261102\n", &changed) ==
        FT_FOCUSMAP_FULL);
}

static void test_a_new_key_twice_in_one_body_is_one_record(void) {
  uint32_t changed;
  fill_with_one_offset_per_bucket();
  CHECK(merge("24x217 100 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == FT_FOCUSMAP_TRUSTS_MAX - 1);
  CHECK(merge("new 50 offset 1 1 20261102\nnew 50 edge 1 2 3 4\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == FT_FOCUSMAP_TRUSTS_MAX);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "new", 50);
  CHECK(t != NULL && t->offset_steps == 1 && t->edges.block_count == 2);
}

static void test_two_new_keys_for_one_place_are_full(void) {
  uint32_t changed;
  fill_with_one_offset_per_bucket();
  CHECK(merge("24x217 150 offset -\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(merge("a 50 offset 1 1 20261102\nb 50 offset 1 1 20261102\n"
              "a 50 edge 1 2 3 4\n",
              &changed) == FT_FOCUSMAP_FULL);
  CHECK(ft_find_focusmap_trust(&g_map, "a", 50) == NULL);
}

static void test_only_known_holder_types_are_written_but_old_keys_stay(void) {
  ft_focusmap_trust t;
  ft_edgeband_history e = {5, 10, 21.5, 3.25};
  ft_focusmap_peak p = {0, 20261120, 2, 0, 0, 0};
  CHECK(parse("# focusmap 2\n"
              "1 1750 offset -620 3 20261116\n"
              "1 1750 8 -620 3 20261116\n") == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 1);
  CHECK(ft_find_focusmap_trust(&g_map, "1", 1750)->offset_steps == -620);
  CHECK(ft_record_focusmap_peak(&g_map, "1", 1750, &p, &t) == FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_edges(&g_map, "1", 1750, &e, &t) == FT_FOCUSMAP_BAD);
  CHECK(ft_find_focusmap_trust(&g_map, "1", 1750)->conf == 3);
}

static void parse_median_map(void) {
  CHECK(parse(HEADER "a 4000 peaks 100/20261101/2/0/0 300/20261102/2/0/0\n"
                     "b 3000 peaks -9000/20261101/2/0/0\n"
                     "b 4000 offset 500 4 20261101\n"
                     "b 4000 7 9000 1 20261101\n") == FT_FOCUSMAP_OK);
}

static void test_median_counts_each_peak_and_an_offset_without_peaks(void) {
  int64_t median = 0;
  parse_median_map();
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 3);
  CHECK(median == 300);
  CHECK(ft_needs_focus_calibration(&g_map, 4000, 299.0, &median));
  CHECK(!ft_needs_focus_calibration(&g_map, 4000, 300.0, &median));
}

static void test_calibration_median_may_be_null(void) {
  parse_median_map();
  CHECK(ft_needs_focus_calibration(&g_map, 4000, 299.0, NULL));
}

static void test_median_of_an_even_count_is_the_mean_of_the_middle_two(void) {
  int64_t median = 0;
  uint32_t changed;
  parse_median_map();
  CHECK(merge("c 4000 peaks 1000/20261101/2/0/0\n", &changed) ==
        FT_FOCUSMAP_OK);
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 4 && median == 400);
}

static void test_median_of_an_even_count_rounds_toward_zero(void) {
  int64_t median = 0;
  CHECK(parse(HEADER "a 4000 peaks -1/20261101/2/0/0 -2/20261101/2/0/0\n") ==
        FT_FOCUSMAP_OK);
  CHECK(ft_get_focusmap_median(&g_map, 4000, &median) == 2 && median == -1);
}

static void test_fewer_than_3_measured_never_warn(void) {
  int64_t median = 0;
  parse_median_map();
  CHECK(!ft_needs_focus_calibration(&g_map, 3000, 1.0, &median));
  CHECK(median == -9000);
}

static void test_nothing_measured_is_0_and_no_warning(void) {
  int64_t median = 0;
  parse_median_map();
  CHECK(ft_get_focusmap_median(&g_map, 2000, &median) == 0);
  CHECK(!ft_needs_focus_calibration(&g_map, 2000, 1.0, &median));
  CHECK(median == 0);
}

static void test_negative_median_counts_by_its_size(void) {
  int64_t median = 0;
  CHECK(parse(HEADER "a 2000 peaks -500/20261101/2/0/0 -600/20261101/2/0/0 "
                     "-700/20261101/2/0/0\n") == FT_FOCUSMAP_OK);
  CHECK(ft_needs_focus_calibration(&g_map, 2000, 599.0, &median));
  CHECK(median == -600);
}

static const char RECORD_LINES[] = HEADER
  "24x217 4000 offset -350 3 20261116\n"
  "24x217 4000 edge 6 120 23000 1500000000\n"
  "24x217-b 1750 edge 1 4 18500 0\n";

static void test_record_lines_round_trip(void) {
  CHECK(parse(RECORD_LINES) == FT_FOCUSMAP_OK);
  CHECK(g_map.trust_count == 2);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 4000);
  CHECK(t->has_offset && t->offset_steps == -350 && t->conf == 3);
  CHECK(t->date_yyyymmdd == 20261116 &&
        t->edges.strip_count == 6 &&
        t->edges.block_count == 120);
  CHECK_NEAR(t->edges.mean_um, 23.0, 1e-9);
  CHECK_NEAR(t->edges.sum_of_squared_deviations_um2, 1500.0, 1e-9);
  t = ft_find_focusmap_trust(&g_map, "24x217-b", 1750);
  CHECK(!t->has_offset && t->edges.block_count == 4);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 1750) == NULL);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, RECORD_LINES) == 0);
}

static void test_record_lines_alone_with_none_for_a_missing_part(void) {
  CHECK(parse(RECORD_LINES) == FT_FOCUSMAP_OK);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217-b", 1750);
  char line[FT_FOCUSMAP_LINE_BYTES];
  CHECK(ft_format_focusmap_offset(t, line) == 0 && line[0] == 0);
  CHECK(ft_format_focusmap_edges(t, line) == strlen(line));
  CHECK(strcmp(line, "24x217-b 1750 edge 1 4 18500 0\n") == 0);
}

static void test_longest_edge_line_fits_a_line(void) {
  char line[FT_FOCUSMAP_LINE_BYTES];
  ft_focusmap_trust big;
  memset(&big, 0, sizeof big);
  memcpy(big.holder, "0123456789012345678901234567890", 31);
  big.bucket = 99950;
  big.edges.strip_count = FT_FOCUSMAP_STRIPS_MAX;
  big.edges.block_count = FT_FOCUSMAP_BLOCKS_MAX;
  big.edges.mean_um = 1e12;
  big.edges.sum_of_squared_deviations_um2 = 1e30;
  CHECK(ft_format_focusmap_edges(&big, line) < FT_FOCUSMAP_LINE_BYTES);
  CHECK(strstr(line, " 999999999 999999999999999999\n") != NULL);
}

static void test_longest_peaks_line_fits_its_buffer(void) {
  char line[FT_FOCUSMAP_PEAKS_LINE_BYTES];
  ft_focusmap_trust big;
  memset(&big, 0, sizeof big);
  memcpy(big.holder, "0123456789012345678901234567890", 31);
  big.bucket = FT_FOCUSMAP_BUCKET_MAX;
  big.peak_count = FT_FOCUSMAP_PEAKS_MAX;
  for(uint32_t index = 0; index < FT_FOCUSMAP_PEAKS_MAX; index++) {
    ft_focusmap_peak longest = {-FT_FOCUSMAP_OFFSET_MAX_STEPS,
                                99991231,
                                FT_FOCUSMAP_CROPS_MAX,
                                FT_FOCUSMAP_MISS_MAX_STEPS,
                                FT_FOCUSMAP_WIDTH_MAX_THOUSANDTHS,
                                FT_FOCUSMAP_TOP_MAX_MILLIONTHS};
    big.peaks_newest_last[index] = longest;
  }
  CHECK(ft_format_focusmap_peaks(&big, line) < FT_FOCUSMAP_PEAKS_LINE_BYTES);
}

static void test_a_peak_keeps_the_edge_history(void) {
  ft_focusmap_trust t;
  char line[FT_FOCUSMAP_LINE_BYTES];
  ft_focusmap_peak p = {-410, 20261116, 2, 0, 0, 0};
  ft_clear_focusmap(&g_map);
  ft_edgeband_history e = {5, 10, 21.5, 3.25};
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &e, &t) ==
        FT_FOCUSMAP_OK);
  ft_format_focusmap_edges(&t, line);
  CHECK(strcmp(line, "24x217 1750 edge 5 10 21500 3250000\n") == 0);
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1750, &p, &t) ==
        FT_FOCUSMAP_OK);
  CHECK(t.edges.block_count == 10 &&
        t.offset_steps == -410 &&
        g_map.trust_count == 1);
}

static void test_records_refuse_bad_keys_dates_offsets_and_values(void) {
  ft_focusmap_trust t;
  ft_focusmap_peak p = {-410, 20261116, 2, 0, 0, 0};
  ft_edgeband_history e = {5, 10, 21.5, 3.25};
  ft_clear_focusmap(&g_map);
  CHECK(ft_record_focusmap_peak(&g_map, "a b", 1750, &p, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1725, &p, &t) ==
        FT_FOCUSMAP_BAD);
  p.date_yyyymmdd = 20261132;
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1750, &p, &t) ==
        FT_FOCUSMAP_BAD);
  p.date_yyyymmdd = 20261116;
  p.offset_from_curve_steps = 1000000;
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 1750, &p, &t) ==
        FT_FOCUSMAP_BAD);
  e.mean_um = NAN;
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &e, &t) ==
        FT_FOCUSMAP_BAD);
  ft_edgeband_history nothing = {0, 0, 0, 0};
  CHECK(ft_record_focusmap_edges(&g_map, "24x217", 1750, &nothing, &t) ==
        FT_FOCUSMAP_BAD);
  CHECK(g_map.trust_count == 0);
}

static void test_records_into_a_full_map_are_full(void) {
  ft_focusmap_trust t;
  ft_focusmap_peak p = {-410, 20261116, 2, 0, 0, 0};
  ft_clear_focusmap(&g_map);
  for(int32_t i = 0; i < FT_FOCUSMAP_TRUSTS_MAX; i++) {
    p.offset_from_curve_steps = i;
    CHECK(ft_record_focusmap_peak(&g_map, "24x217", 50 * (i + 1), &p, &t) ==
          FT_FOCUSMAP_OK);
  }
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 50 * 65, &p, &t) ==
        FT_FOCUSMAP_FULL);
  uint32_t changed;
  CHECK(merge("i 50 offset 1 1 20261116\n", &changed) == FT_FOCUSMAP_FULL);
  CHECK(merge("24x217 50 offset 7 1 20261116\n", &changed) == FT_FOCUSMAP_OK);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 50)->offset_steps == 7);
}

static void test_peaks_line_round_trips_with_their_median_as_offset(void) {
  const char* text = HEADER
    "24x217 6300 peaks -785/20261124/5/370/312/66000 -700/20261125/2/40/0/0\n";
  CHECK(parse(text) == FT_FOCUSMAP_OK);
  const ft_focusmap_trust* t = ft_find_focusmap_trust(&g_map, "24x217", 6300);
  CHECK(t != NULL && t->peak_count == 2);
  CHECK(t->peaks_newest_last[0].offset_from_curve_steps == -785 &&
        t->peaks_newest_last[0].crop_count == 5);
  CHECK(t->peaks_newest_last[0].miss_from_prior_steps == 370 &&
        t->peaks_newest_last[0].measured_k_per_model_thousandths_or_0 == 312);
  CHECK(t->has_offset && t->offset_steps == -742 && t->conf == 2);
  CHECK(t->date_yyyymmdd == 20261125);
  ft_format_focusmap(&g_map, g_text, sizeof g_text);
  CHECK(strcmp(g_text, text) == 0);
}

static void record_a_peak_onto_an_old_offset(ft_focusmap_trust* written) {
  CHECK(parse(HEADER "24x217 2450 offset 770 2 20261121\n") == FT_FOCUSMAP_OK);
  ft_focusmap_peak peak = {816, 20261125, 2, 46, 550, 81000};
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 2450, &peak, written) ==
        FT_FOCUSMAP_OK);
}

static void test_an_old_offset_becomes_the_oldest_peak_once_a_result_comes(
  void) {
  ft_focusmap_trust written;
  char line[FT_FOCUSMAP_PEAKS_LINE_BYTES];
  record_a_peak_onto_an_old_offset(&written);
  CHECK(written.peak_count == 2 &&
        written.peaks_newest_last[0].offset_from_curve_steps == 770);
  CHECK(written.peaks_newest_last[0].crop_count == 0 &&
        written.offset_steps == 793);
  CHECK(ft_format_focusmap_peaks(&written, line) > 0);
  CHECK(strcmp(line,
               "24x217 2450 peaks 770/20261121/0/0/0/0 "
               "816/20261125/2/46/550/81000\n") == 0);
}

static void test_the_newest_eight_peaks_are_kept(void) {
  ft_focusmap_trust written;
  record_a_peak_onto_an_old_offset(&written);
  for(int i = 0; i < 9; i++) {
    ft_focusmap_peak p = {100 * i, 20261126, 3, 10, 0, 0};
    CHECK(ft_record_focusmap_peak(&g_map, "24x217", 2450, &p, &written) ==
          FT_FOCUSMAP_OK);
  }
  CHECK(written.peak_count == FT_FOCUSMAP_PEAKS_MAX);
  CHECK(written.peaks_newest_last[0].offset_from_curve_steps == 100 &&
        written.peaks_newest_last[7].offset_from_curve_steps == 800);
  CHECK(written.offset_steps == 450);
}

static void test_peak_records_refuse_bad_bounds_and_unknown_holders(void) {
  ft_focusmap_trust written;
  record_a_peak_onto_an_old_offset(&written);
  ft_focusmap_peak bad = {0, 20261125, 100, 0, 0, 0};
  CHECK(ft_record_focusmap_peak(&g_map, "24x217", 2450, &bad, &written) ==
        FT_FOCUSMAP_BAD);
  ft_focusmap_peak peak = {816, 20261125, 2, 46, 550, 81000};
  CHECK(ft_record_focusmap_peak(&g_map, "nope", 2450, &peak, &written) ==
        FT_FOCUSMAP_BAD);
}

static void test_a_put_peaks_line_and_its_delete(void) {
  ft_err error;
  uint32_t changed;
  ft_clear_focusmap(&g_map);
  const char* put = "24x217 3150 peaks -1155/20261117/7/1900/0\n";
  CHECK(ft_merge_focusmap(&g_map, put, strlen(put), &changed, &error) ==
        FT_FOCUSMAP_OK);
  CHECK(ft_find_focusmap_trust(&g_map, "24x217", 3150)->offset_steps == -1155);
  const char* drop = "24x217 3150 peaks -\n";
  CHECK(ft_merge_focusmap(&g_map, drop, strlen(drop), &changed, &error) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 1 && ft_find_focusmap_trust(&g_map, "24x217", 3150) == NULL);
}

static void test_base_is_own_between_by_scale_nearest_or_the_curve(void) {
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
}

static void parse_scored_peaks_at_6300(void) {
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/0/60000 "
                     "2/20261121/2/0/0 3/20261122/3/0/0/80000 "
                     "4/20261122/3/0/0/70000\n") == FT_FOCUSMAP_OK);
}

static void test_typical_is_the_median_score_and_a_five_part_entry_has_none(
  void) {
  parse_scored_peaks_at_6300();
  CHECK(fabs(ft_get_focusmap_typical(&g_map, "24x217", 6300) - 0.07) < 1e-9);
}

static void test_typical_falls_back_to_the_nearest_bucket_with_scores(void) {
  parse_scored_peaks_at_6300();
  CHECK(fabs(ft_get_focusmap_typical(&g_map, "24x217", 3000) - 0.07) < 1e-9);
  CHECK(ft_get_focusmap_typical(&g_map, "6x6", 3000) == 0);
}

static void test_a_seventh_part_or_a_trailing_slash_is_not_an_entry(void) {
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/0/60000/9\n") ==
        FT_FOCUSMAP_BAD);
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/0/\n") ==
        FT_FOCUSMAP_BAD);
}

static void test_width_is_the_median_of_the_measured_ratios(void) {
  CHECK(parse(HEADER "24x217 6300 peaks 1/20261120/3/0/300 2/20261121/2/0/0 "
                     "3/20261122/3/0/500\n") == FT_FOCUSMAP_OK);
  CHECK(fabs(ft_get_focusmap_width(&g_map, "24x217", 6300) - 0.4) < 1e-9);
  CHECK(ft_get_focusmap_width(&g_map, "24x217", 3000) == 0);
}

static void test_skipping_crops_needs_8_searched_results(void) {
  CHECK(parse(HEADER "24x217 1500 peaks 0/20261101/2/100/0 0/20261102/2/100/0 "
                     "0/20261103/2/100/0 0/20261104/2/100/0 "
                     "0/20261105/2/100/0 0/20261106/2/100/0 "
                     "0/20261107/2/100/0\n") == FT_FOCUSMAP_OK);
  CHECK(ft_can_skip_focus_crops(&g_map, "24x217", 5000) == false);
}

static void test_skip_takes_the_90th_percentile_of_searched_misses(void) {
  CHECK(parse(HEADER
              "24x217 1500 peaks 0/20261101/2/100/0 0/20261102/2/100/0 "
              "0/20261103/2/100/0 0/20261104/2/100/0 "
              "0/20261105/2/100/0 0/20261106/2/100/0 "
              "0/20261107/2/100/0 0/20261108/0/9999/0\n"
              "24x217 6300 peaks 0/20261109/2/900/0\n") == FT_FOCUSMAP_OK);
  CHECK(ft_can_skip_focus_crops(&g_map, "24x217", 4000) == true);
  CHECK(ft_can_skip_focus_crops(&g_map, "24x217", 3000) == false);
}

int main(void) {
  test_peaks_line_round_trips_with_their_median_as_offset();
  test_an_old_offset_becomes_the_oldest_peak_once_a_result_comes();
  test_the_newest_eight_peaks_are_kept();
  test_peak_records_refuse_bad_bounds_and_unknown_holders();
  test_a_put_peaks_line_and_its_delete();
  test_base_is_own_between_by_scale_nearest_or_the_curve();
  test_typical_is_the_median_score_and_a_five_part_entry_has_none();
  test_typical_falls_back_to_the_nearest_bucket_with_scores();
  test_a_seventh_part_or_a_trailing_slash_is_not_an_entry();
  test_width_is_the_median_of_the_measured_ratios();
  test_skipping_crops_needs_8_searched_results();
  test_skip_takes_the_90th_percentile_of_searched_misses();
  test_bucket_is_the_nearest_50_of_ppi_times_bin();
  test_bucket_does_not_clamp_to_the_lowest_scale();
  test_holder_key_is_1_to_31_of_alnum_dot_underscore_dash();
  test_canonical_text_round_trips_byte_for_byte();
  test_pieces_join_to_the_whole_text();
  test_order_comments_blank_lines_cr_and_cells_leave_the_map();
  test_parse_keeps_the_later_of_a_repeated_key();
  test_empty_text_is_an_empty_map();
  test_format_cut_short_returns_the_length_it_needs();
  test_version_2_file_reads_whole_and_drops_its_cells();
  test_corrupt_file_is_an_empty_map_with_the_line_named();
  test_m2_at_its_18_digit_maximum_is_read();
  test_merge_sets_parts_and_skips_comment_lines();
  test_merge_with_a_bad_line_changes_nothing();
  test_merge_refuses_an_edge_history_of_nothing();
  test_merge_refuses_cells_and_changes_nothing();
  test_deleting_what_is_not_there_changes_nothing();
  test_deleting_one_part_keeps_the_other();
  test_record_goes_with_its_last_part();
  test_deleting_the_offset_deletes_the_peaks();
  test_merge_into_a_full_map_is_full_and_changes_nothing();
  test_replacing_a_record_in_a_full_map_is_fine();
  test_merge_counts_new_keys_before_its_deletes();
  test_a_new_key_twice_in_one_body_is_one_record();
  test_two_new_keys_for_one_place_are_full();
  test_only_known_holder_types_are_written_but_old_keys_stay();
  test_record_lines_round_trip();
  test_record_lines_alone_with_none_for_a_missing_part();
  test_longest_edge_line_fits_a_line();
  test_longest_peaks_line_fits_its_buffer();
  test_a_peak_keeps_the_edge_history();
  test_records_refuse_bad_keys_dates_offsets_and_values();
  test_records_into_a_full_map_are_full();
  test_median_counts_each_peak_and_an_offset_without_peaks();
  test_calibration_median_may_be_null();
  test_median_of_an_even_count_is_the_mean_of_the_middle_two();
  test_median_of_an_even_count_rounds_toward_zero();
  test_fewer_than_3_measured_never_warn();
  test_nothing_measured_is_0_and_no_warning();
  test_negative_median_counts_by_its_size();
  return TEST_DONE();
}
