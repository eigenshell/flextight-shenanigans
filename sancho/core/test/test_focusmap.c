/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_focusmap.h"
#include "test/ftest.h"

#define HEADER_TEXT                                             \
  "# focusmap 3\n"                                              \
  "# holder scale peaks offset/date/crops/miss/width/top ...\n" \
  "# holder scale offset offset conf date\n"                    \
  "# holder scale edge strips blocks mean_nm m2_nm2\n"
static const char HEADER[] = HEADER_TEXT;
static const char ONE_LINE[] = "24x217 4000 offset -350 3 20261114\n";
static const char ONE[] = HEADER_TEXT "24x217 4000 offset -350 3 20261114\n";
static const char OFFSET_AND_EDGE_HISTORY_THEN_OTHER_PEAKS[] = HEADER_TEXT
  "24x217 4000 offset -340 2 20261116\n"
  "24x217 4000 edge 6 120 23000 1500000000\n"
  "24x217 6300 peaks -785/20261124/5/370/312/66000\n";
static const char VERSION_2_WITH_MIGRATED_CELLS[] =
  "# focusmap 2\n# holder scale block offset conf date [suspect]\n"
  "24x217 4000 offset -300 1 20261115\n"
  "24x217 4000 12 -350 3 20261114\n"
  "24x217 4000 13 -300 1 20261115\n";
static const char VERSION_2_STORED_WITHOUT_CELLS[] = HEADER_TEXT
  "24x217 4000 offset -300 1 20261115\n"
  "24x217 4000 edge 1 2 3000 4000000\n";

static sc_focusmap g_focusmap;
static char g_stored[FT_FOCUSMAP_TEXT_BYTES];
static uint32_t g_stores;
static bool g_is_store_failing;
static char g_big[FT_FOCUSMAP_TEXT_BYTES + 2];

static char g_flush_text[FT_FOCUSMAP_TEXT_BYTES];
static const char* g_line_to_merge_during_store;
static sc_focusmap_status g_status_seen_by_store;

static void merge_from_the_store(const char* line) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  g_status_seen_by_store = sc_focusmap_get_status(&g_focusmap);
  CHECK(sc_focusmap_merge(&g_focusmap, line, strlen(line), &changed, reason) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 1);
}

static int32_t store_text_in_ram(void* context, const char* text,
                                 size_t length) {
  (void)context;
  const char* line = g_line_to_merge_during_store;
  g_line_to_merge_during_store = NULL;
  if(line != NULL) merge_from_the_store(line);
  if(g_is_store_failing) return -1;
  CHECK(length < sizeof g_stored && strlen(text) == length);
  memcpy(g_stored, text, length + 1);
  g_stores++;
  return 0;
}

static bool g_is_out_of_memory;
static uint32_t g_allocations;
static uint32_t g_releases;
static size_t g_asked_bytes;

static char* allocate_the_flush_text(void* context, size_t bytes) {
  (void)context;
  g_asked_bytes = bytes;
  if(g_is_out_of_memory || bytes > sizeof g_flush_text) return NULL;
  g_allocations++;
  return g_flush_text;
}

static void release_the_flush_text(void* context, char* bytes) {
  (void)context;
  CHECK(bytes == g_flush_text);
  g_releases++;
}

static const sc_focusmap_buffer g_buffer = {allocate_the_flush_text,
                                            release_the_flush_text, NULL};

static int32_t flush_map(sc_focusmap* focusmap) {
  return sc_focusmap_flush(focusmap, &g_buffer);
}

static void test_missing_file_gives_an_empty_clean_map(void) {
  char reason[SC_FOCUSMAP_REASON_MAX], text[FT_FOCUSMAP_TEXT_BYTES];
  CHECK(sc_focusmap_load(&g_focusmap, NULL, 0, reason) == SC_FOCUSMAP_MISSING);
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == 0);
  CHECK(g_allocations == 0);
  CHECK(sc_focusmap_text(&g_focusmap, text, sizeof text) == strlen(HEADER));
  CHECK(strcmp(text, HEADER) == 0);
}

static void test_merge_is_dirty_and_stored_only_on_flush(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  CHECK(sc_focusmap_merge(&g_focusmap, ONE_LINE, strlen(ONE_LINE), &changed,
                          reason) == FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_stores == 0);
  sc_focusmap_status status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty &&
        status.holder_bucket_records == 1 &&
        !status.is_store_failed);
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == 1);
  CHECK(strcmp(g_stored, ONE) == 0);
  CHECK(g_asked_bytes == sizeof ONE && g_allocations == 1 && g_releases == 1);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
}

static void test_flush_of_a_clean_map_stores_nothing(void) {
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == 1);
  CHECK(g_allocations == 1);
}

static void test_bad_line_merges_nothing_and_says_why(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  const char* bad =
    "24x217 3000 offset -300 1 20261114\n24x217 4000 x 1 1 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, bad, strlen(bad), &changed, reason) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(reason,
               "focusmap line 2: the third word is peaks, offset or edge") ==
        0);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  CHECK(sc_focusmap_get_status(&g_focusmap).holder_bucket_records == 1);
}

static void test_cell_line_is_refused(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  const char* cell = "24x217 4000 12 -350 3 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, cell, strlen(cell), &changed, reason) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(reason, "focusmap line 1: the map keeps no cells") == 0);
}

static void test_deleting_a_missing_record_is_not_dirty(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  const char* drop = "x 4000 offset -\n";
  CHECK(sc_focusmap_merge(&g_focusmap, drop, strlen(drop), &changed, reason) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 0 && !sc_focusmap_get_status(&g_focusmap).is_dirty);
}

static void test_failed_store_stays_dirty_until_a_store_works(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  const char* more = "24x217 3000 offset -300 1 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, more, strlen(more), &changed, reason) ==
        FT_FOCUSMAP_OK);
  g_is_store_failing = true;
  CHECK(flush_map(&g_focusmap) == -1);
  sc_focusmap_status status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty && status.is_store_failed);
  g_is_store_failing = false;
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == 2);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(!status.is_dirty &&
        !status.is_store_failed &&
        status.holder_bucket_records == 2);
}

static void test_stored_file_loads_clean(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  CHECK(sc_focusmap_load(&g_focusmap, ONE, strlen(ONE), reason) ==
        SC_FOCUSMAP_LOADED);
  sc_focusmap_status status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.origin == SC_FOCUSMAP_LOADED &&
        status.holder_bucket_records == 1);
  CHECK(!status.is_dirty);
}

static void test_corrupt_file_loads_empty_with_the_reason(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  CHECK(sc_focusmap_load(&g_focusmap, "garbage\n", 8, reason) ==
        SC_FOCUSMAP_CORRUPT_STARTED_EMPTY);
  CHECK(strcmp(reason, "focusmap: the first line is not # focusmap 3") == 0);
  CHECK(sc_focusmap_get_status(&g_focusmap).holder_bucket_records == 0);
}

static void test_text_one_byte_longer_than_any_map_is_corrupt(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  memcpy(g_big, ONE, strlen(ONE));
  memset(g_big + strlen(ONE), '\n', sizeof g_big - strlen(ONE));
  CHECK(sc_focusmap_load(&g_focusmap, g_big, FT_FOCUSMAP_TEXT_BYTES + 1,
                         reason) == SC_FOCUSMAP_CORRUPT_STARTED_EMPTY);
  CHECK(strcmp(reason, "focusmap: longer than 37120 bytes") == 0);
}

static void test_holder_records_load_back_as_stored(void) {
  const char* records = OFFSET_AND_EDGE_HISTORY_THEN_OTHER_PEAKS;
  char reason[SC_FOCUSMAP_REASON_MAX], text[FT_FOCUSMAP_TEXT_BYTES];
  uint32_t changed = 0;
  sc_focusmap_load(&g_focusmap, NULL, 0, reason);
  CHECK(sc_focusmap_merge(&g_focusmap, records, strlen(records), &changed,
                          reason) == FT_FOCUSMAP_OK);
  CHECK(changed == 3 &&
        sc_focusmap_get_status(&g_focusmap).holder_bucket_records == 2);
  CHECK(flush_map(&g_focusmap) == 0 && strcmp(g_stored, records) == 0);
  CHECK(sc_focusmap_load(&g_focusmap, g_stored, strlen(g_stored), reason) ==
        SC_FOCUSMAP_LOADED);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  sc_focusmap_text(&g_focusmap, text, sizeof text);
  CHECK(strcmp(text, records) == 0);
}

static void test_pieces_join_to_the_whole_text_then_nothing(void) {
  char text[FT_FOCUSMAP_TEXT_BYTES];
  sc_focusmap_text(&g_focusmap, text, sizeof text);
  char piece[SC_FOCUSMAP_PIECE_MAX];
  uint32_t next = 0;
  size_t joined = 0, n;
  while((n = sc_focusmap_text_piece(&g_focusmap, &next, piece)) > 0) {
    CHECK(memcmp(text + joined, piece, n) == 0);
    joined += n;
  }
  CHECK(joined == strlen(OFFSET_AND_EDGE_HISTORY_THEN_OTHER_PEAKS));
  CHECK(sc_focusmap_text_piece(&g_focusmap, &next, piece) == 0);
}

static void test_merge_between_two_pieces_shows_in_the_later_pieces(void) {
  char reason[SC_FOCUSMAP_REASON_MAX], piece[SC_FOCUSMAP_PIECE_MAX];
  uint32_t changed = 0;
  uint32_t next = 0;
  CHECK(sc_focusmap_text_piece(&g_focusmap, &next, piece) > 0);
  CHECK(sc_focusmap_text_piece(&g_focusmap, &next, piece) > 0);
  CHECK(strstr(piece, "24x217 4000 offset -340") != NULL);
  const char* peaks = "24x217 6300 peaks -700/20261125/5/370/312/66000\n";
  CHECK(sc_focusmap_merge(&g_focusmap, peaks, strlen(peaks), &changed,
                          reason) == FT_FOCUSMAP_OK);
  CHECK(sc_focusmap_text_piece(&g_focusmap, &next, piece) > 0);
  CHECK(strstr(piece, "24x217 6300 peaks -700/20261125") != NULL);
  const char* old_peaks = "24x217 6300 peaks -785/20261124/5/370/312/66000\n";
  CHECK(sc_focusmap_merge(&g_focusmap, old_peaks, strlen(old_peaks), &changed,
                          reason) == FT_FOCUSMAP_OK);
}

static void test_edge_line_alone_changes_history_and_keeps_offset(void) {
  char reason[SC_FOCUSMAP_REASON_MAX], text[FT_FOCUSMAP_TEXT_BYTES];
  uint32_t changed = 0;
  const char* edge = "24x217 4000 edge 7 130 23100 1600000000\n";
  CHECK(sc_focusmap_merge(&g_focusmap, edge, strlen(edge), &changed, reason) ==
        FT_FOCUSMAP_OK);
  sc_focusmap_text(&g_focusmap, text, sizeof text);
  CHECK(strstr(text,
               "24x217 4000 offset -340 2 20261116\n"
               "24x217 4000 edge 7 130 23100 1600000000\n") != NULL);
}

static void test_old_cells_dropped_on_load_clean_and_left_out_of_next_store(
  void) {
  const char* old = VERSION_2_WITH_MIGRATED_CELLS;
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  g_stores = 0;
  CHECK(sc_focusmap_load(&g_focusmap, old, strlen(old), reason) ==
        SC_FOCUSMAP_LOADED);
  sc_focusmap_status status = sc_focusmap_get_status(&g_focusmap);
  CHECK(!status.is_dirty && status.holder_bucket_records == 1);
  const char* join = "24x217 4000 edge 1 2 3000 4000000\n";
  CHECK(sc_focusmap_merge(&g_focusmap, join, strlen(join), &changed, reason) ==
        FT_FOCUSMAP_OK);
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == 1);
  CHECK(strcmp(g_stored, VERSION_2_STORED_WITHOUT_CELLS) == 0);
}

static void test_the_store_may_call_back_and_a_merge_meanwhile_stays_dirty(
  void) {
  const char* stored_line = "24x217 5000 offset -310 1 20261116\n";
  const char* line_merged_meanwhile = "24x217 6000 offset -320 1 20261116\n";
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  CHECK(sc_focusmap_merge(&g_focusmap, stored_line, strlen(stored_line),
                          &changed, reason) == FT_FOCUSMAP_OK);
  uint32_t stores_before = g_stores;
  g_line_to_merge_during_store = line_merged_meanwhile;
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == stores_before + 1);
  CHECK(g_status_seen_by_store.is_dirty == false);
  CHECK(strstr(g_stored, "5000 offset -310") != NULL);
  CHECK(strstr(g_stored, "6000 offset -320") == NULL);
  CHECK(sc_focusmap_get_status(&g_focusmap).is_dirty);
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == stores_before + 2);
  CHECK(strstr(g_stored, "6000 offset -320") != NULL);
  CHECK(sc_focusmap_get_status(&g_focusmap).is_dirty == false);
}

static void test_out_of_memory_stores_nothing_and_stays_dirty(void) {
  const char* line = "24x217 7000 offset -330 1 20261116\n";
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  CHECK(sc_focusmap_merge(&g_focusmap, line, strlen(line), &changed, reason) ==
        FT_FOCUSMAP_OK);
  uint32_t stores_before = g_stores;
  uint32_t releases_before = g_releases;
  g_is_out_of_memory = true;
  CHECK(flush_map(&g_focusmap) == SC_FOCUSMAP_FLUSH_OUT_OF_MEMORY);
  g_is_out_of_memory = false;
  sc_focusmap_status status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty && status.is_store_failed && g_stores == stores_before);
  CHECK(g_releases == releases_before);
  CHECK(flush_map(&g_focusmap) == 0 && g_stores == stores_before + 1);
  CHECK(g_asked_bytes == strlen(g_stored) + 1);
}

static void test_flush_without_a_store_only_clears_dirty(void) {
  sc_focusmap storeless;
  char reason[SC_FOCUSMAP_REASON_MAX];
  uint32_t changed = 0;
  sc_focusmap_init(&storeless, NULL, NULL);
  CHECK(sc_focusmap_merge(&storeless, ONE_LINE, strlen(ONE_LINE), &changed,
                          reason) == FT_FOCUSMAP_OK);
  CHECK(sc_focusmap_get_status(&storeless).is_dirty);
  CHECK(flush_map(&storeless) == 0);
  sc_focusmap_status status = sc_focusmap_get_status(&storeless);
  CHECK(!status.is_dirty &&
        !status.is_store_failed &&
        status.holder_bucket_records == 1);
  sc_focusmap_destroy(&storeless);
}

static void test_emptying_stores_the_empty_map_at_once(void) {
  char reason[SC_FOCUSMAP_REASON_MAX];
  CHECK(sc_focusmap_load(&g_focusmap, ONE, strlen(ONE), reason) ==
        SC_FOCUSMAP_LOADED);
  g_is_store_failing = true;
  CHECK(sc_focusmap_empty_and_store(&g_focusmap) == -1);
  sc_focusmap_status status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.holder_bucket_records == 0 &&
        status.is_dirty &&
        status.is_store_failed);
  g_is_store_failing = false;
  uint32_t stores_before = g_stores;
  CHECK(sc_focusmap_empty_and_store(&g_focusmap) == 0);
  CHECK(g_stores == stores_before + 1 && strcmp(g_stored, HEADER) == 0);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(!status.is_dirty && !status.is_store_failed);
}

int main(void) {
  sc_focusmap_init(&g_focusmap, store_text_in_ram, NULL);
  test_missing_file_gives_an_empty_clean_map();
  test_merge_is_dirty_and_stored_only_on_flush();
  test_flush_of_a_clean_map_stores_nothing();
  test_bad_line_merges_nothing_and_says_why();
  test_cell_line_is_refused();
  test_deleting_a_missing_record_is_not_dirty();
  test_failed_store_stays_dirty_until_a_store_works();
  test_stored_file_loads_clean();
  test_corrupt_file_loads_empty_with_the_reason();
  test_text_one_byte_longer_than_any_map_is_corrupt();
  test_holder_records_load_back_as_stored();
  test_pieces_join_to_the_whole_text_then_nothing();
  test_merge_between_two_pieces_shows_in_the_later_pieces();
  test_edge_line_alone_changes_history_and_keeps_offset();
  test_old_cells_dropped_on_load_clean_and_left_out_of_next_store();
  test_the_store_may_call_back_and_a_merge_meanwhile_stays_dirty();
  test_out_of_memory_stores_nothing_and_stays_dirty();
  test_emptying_stores_the_empty_map_at_once();
  sc_focusmap_destroy(&g_focusmap);
  test_flush_without_a_store_only_clears_dirty();
  return TEST_DONE();
}
