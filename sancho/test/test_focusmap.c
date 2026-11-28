/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_focusmap: loading (missing, loaded, corrupt, an old file's cell
 * lines dropped), merges all or none and dirty, a store only when flushed
 * and dirty, a failed store kept dirty and visible, the holder + bucket
 * records stored and loaded back. */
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
/* a holder + bucket's offset and edge history, another's peaks */
static const char TRUST[] = HEADER_TEXT
  "24x217 4000 offset -340 2 20261116\n"
  "24x217 4000 edge 6 120 23000 1500000000\n"
  "24x217 6300 peaks -785/20261124/5/370/312/66000\n";
/* version 2 with the cells the version 1 migration left */
static const char OLD[] =
  "# focusmap 2\n# holder scale block offset conf date [suspect]\n"
  "24x217 4000 offset -300 1 20261115\n"
  "24x217 4000 12 -350 3 20261114\n"
  "24x217 4000 13 -300 1 20261115\n";
static const char OLD_STORED[] = HEADER_TEXT
  "24x217 4000 offset -300 1 20261115\n"
  "24x217 4000 edge 1 2 3000 4000000\n";

static sc_focusmap g_focusmap;
static char g_stored[FT_FOCUSMAP_TEXT_MAX];
static uint32_t g_stores;
static bool g_is_store_failing;
static char g_big[FT_FOCUSMAP_TEXT_MAX + 2];

/* the store: the map's text, as a store formats it */
static int32_t keep_store(void* context, const ft_focusmap* map) {
  (void)context;
  if(g_is_store_failing) return -1;
  size_t length = ft_format_focusmap(map, g_stored, sizeof g_stored);
  CHECK(length < sizeof g_stored && strlen(g_stored) == length);
  g_stores++;
  return 0;
}

int main(void) {
  char reason[SC_FOCUSMAP_REASON_MAX], text[FT_FOCUSMAP_TEXT_MAX];
  uint32_t changed = 0;
  sc_focusmap_status status;

  sc_focusmap_init(&g_focusmap, keep_store, NULL);
  /* no file: empty, clean; a flush stores nothing */
  CHECK(sc_focusmap_load(&g_focusmap, NULL, 0, reason) == SC_FOCUSMAP_MISSING);
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 0);
  CHECK(sc_focusmap_text(&g_focusmap, text, sizeof text) == strlen(HEADER));
  CHECK(strcmp(text, HEADER) == 0);

  /* a merge: in RAM, dirty, not stored until a flush */
  CHECK(sc_focusmap_merge(&g_focusmap, ONE_LINE, strlen(ONE_LINE), &changed,
                          reason) == FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_stores == 0);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty && status.records == 1 && !status.is_store_failed);
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 1);
  CHECK(strcmp(g_stored, ONE) == 0);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  /* clean: the next flush stores nothing */
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 1);

  /* a bad line: nothing merged, still clean, the reason */
  const char* bad =
    "24x217 3000 offset -300 1 20261114\n24x217 4000 x 1 1 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, bad, strlen(bad), &changed, reason) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(reason,
               "focusmap line 2: the third word is peaks, offset or edge") ==
        0);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  CHECK(sc_focusmap_get_status(&g_focusmap).records == 1);
  /* a cell: refused, the map keeps none */
  const char* cell = "24x217 4000 12 -350 3 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, cell, strlen(cell), &changed, reason) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(reason, "focusmap line 1: the map keeps no cells") == 0);
  /* deleting a missing record changes nothing: not dirty */
  const char* drop = "x 4000 offset -\n";
  CHECK(sc_focusmap_merge(&g_focusmap, drop, strlen(drop), &changed, reason) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 0 && !sc_focusmap_get_status(&g_focusmap).is_dirty);

  /* a failed store: still dirty, visible; the next good one clears it */
  const char* more = "24x217 3000 offset -300 1 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, more, strlen(more), &changed, reason) ==
        FT_FOCUSMAP_OK);
  g_is_store_failing = true;
  CHECK(sc_focusmap_flush(&g_focusmap) == -1);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty && status.is_store_failed);
  g_is_store_failing = false;
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 2);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(!status.is_dirty && !status.is_store_failed && status.records == 2);

  /* a stored file: loaded, clean */
  CHECK(sc_focusmap_load(&g_focusmap, ONE, strlen(ONE), reason) ==
        SC_FOCUSMAP_LOADED);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.origin == SC_FOCUSMAP_LOADED && status.records == 1);
  CHECK(!status.is_dirty);
  /* a corrupt one: empty, the reason */
  CHECK(sc_focusmap_load(&g_focusmap, "garbage\n", 8, reason) ==
        SC_FOCUSMAP_CORRUPT);
  CHECK(strcmp(reason, "focusmap: the first line is not # focusmap 3") == 0);
  CHECK(sc_focusmap_get_status(&g_focusmap).records == 0);
  /* longer than any map: corrupt (the caller read one byte too many) */
  memcpy(g_big, ONE, strlen(ONE));
  memset(g_big + strlen(ONE), '\n', sizeof g_big - strlen(ONE));
  CHECK(sc_focusmap_load(&g_focusmap, g_big, FT_FOCUSMAP_TEXT_MAX + 1,
                         reason) == SC_FOCUSMAP_CORRUPT);
  CHECK(strcmp(reason, "focusmap: longer than 37120 bytes") == 0);

  /* holder + bucket records: merged, stored, loaded back the same */
  sc_focusmap_load(&g_focusmap, NULL, 0, reason);
  CHECK(sc_focusmap_merge(&g_focusmap, TRUST, strlen(TRUST), &changed,
                          reason) == FT_FOCUSMAP_OK);
  CHECK(changed == 3 && sc_focusmap_get_status(&g_focusmap).records == 2);
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && strcmp(g_stored, TRUST) == 0);
  CHECK(sc_focusmap_load(&g_focusmap, g_stored, strlen(g_stored), reason) ==
        SC_FOCUSMAP_LOADED);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  sc_focusmap_text(&g_focusmap, text, sizeof text);
  CHECK(strcmp(text, TRUST) == 0);
  /* a piece at a time: the same text, then nothing */
  char piece[SC_FOCUSMAP_PIECE_MAX];
  uint32_t next = 0;
  size_t joined = 0, n;
  while((n = sc_focusmap_text_piece(&g_focusmap, &next, piece)) > 0) {
    CHECK(memcmp(text + joined, piece, n) == 0);
    joined += n;
  }
  CHECK(joined == strlen(TRUST));
  CHECK(sc_focusmap_text_piece(&g_focusmap, &next, piece) == 0);
  /* an edge line on its own changes the history, keeps the offset */
  const char* edge = "24x217 4000 edge 7 130 23100 1600000000\n";
  CHECK(sc_focusmap_merge(&g_focusmap, edge, strlen(edge), &changed, reason) ==
        FT_FOCUSMAP_OK);
  sc_focusmap_text(&g_focusmap, text, sizeof text);
  CHECK(strstr(text,
               "24x217 4000 offset -340 2 20261116\n"
               "24x217 4000 edge 7 130 23100 1600000000\n") != NULL);

  /* an old file's cells: dropped on load, clean (the file keeps them
   * until the next store, which leaves them out) */
  g_stores = 0;
  CHECK(sc_focusmap_load(&g_focusmap, OLD, strlen(OLD), reason) ==
        SC_FOCUSMAP_LOADED);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(!status.is_dirty && status.records == 1);
  const char* join = "24x217 4000 edge 1 2 3000 4000000\n";
  CHECK(sc_focusmap_merge(&g_focusmap, join, strlen(join), &changed, reason) ==
        FT_FOCUSMAP_OK);
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 1);
  CHECK(strcmp(g_stored, OLD_STORED) == 0);

  sc_focusmap_destroy(&g_focusmap);
  return TEST_DONE();
}
