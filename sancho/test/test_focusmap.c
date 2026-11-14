/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_focusmap: loading (missing, loaded, corrupt), merges all or none and
 * dirty, a store only when flushed and dirty, a failed store kept dirty
 * and visible. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_focusmap.h"
#include "test/ftest.h"

static const char HEADER[] =
  "# focusmap 1\n# holder scale block offset conf date\n";
static const char ONE[] =
  "# focusmap 1\n# holder scale block offset conf date\n"
  "24x217 4000 12 -350 3 20261114\n";

static sc_focusmap g_focusmap;
static char g_stored[FT_FOCUSMAP_TEXT_MAX];
static uint32_t g_stores;
static bool g_is_store_failing;
static char g_big[FT_FOCUSMAP_TEXT_MAX + 2];

static int32_t keep_store(void* context, const char* text, size_t length) {
  (void)context;
  if(g_is_store_failing) return -1;
  CHECK(length < sizeof g_stored && strlen(text) == length);
  memcpy(g_stored, text, length + 1);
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
  CHECK(sc_focusmap_merge(&g_focusmap, "24x217 4000 12 -350 3 20261114\n", 31,
                          &changed, reason) == FT_FOCUSMAP_OK);
  CHECK(changed == 1 && g_stores == 0);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty && status.cells == 1 && !status.is_store_failed);
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 1);
  CHECK(strcmp(g_stored, ONE) == 0);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  /* clean: the next flush stores nothing */
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 1);

  /* a bad line: nothing merged, still clean, the reason */
  const char* bad =
    "24x217 4000 13 -300 1 20261114\n24x217 4000 x 1 1 20261114\n";
  CHECK(sc_focusmap_merge(&g_focusmap, bad, strlen(bad), &changed, reason) ==
        FT_FOCUSMAP_BAD);
  CHECK(strcmp(reason, "focusmap line 2: block: a whole number 0..999") == 0);
  CHECK(!sc_focusmap_get_status(&g_focusmap).is_dirty);
  CHECK(sc_focusmap_get_status(&g_focusmap).cells == 1);
  /* deleting a missing cell changes nothing: not dirty */
  CHECK(sc_focusmap_merge(&g_focusmap, "x 4000 1 -\n", 11, &changed, reason) ==
        FT_FOCUSMAP_OK);
  CHECK(changed == 0 && !sc_focusmap_get_status(&g_focusmap).is_dirty);

  /* a failed store: still dirty, visible; the next good one clears it */
  CHECK(sc_focusmap_merge(&g_focusmap, "24x217 4000 13 -300 1 20261114\n", 31,
                          &changed, reason) == FT_FOCUSMAP_OK);
  g_is_store_failing = true;
  CHECK(sc_focusmap_flush(&g_focusmap) == -1);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.is_dirty && status.is_store_failed);
  g_is_store_failing = false;
  CHECK(sc_focusmap_flush(&g_focusmap) == 0 && g_stores == 2);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(!status.is_dirty && !status.is_store_failed && status.cells == 2);

  /* a stored file: loaded, clean */
  CHECK(sc_focusmap_load(&g_focusmap, ONE, strlen(ONE), reason) ==
        SC_FOCUSMAP_LOADED);
  status = sc_focusmap_get_status(&g_focusmap);
  CHECK(status.origin == SC_FOCUSMAP_LOADED && status.cells == 1);
  CHECK(!status.is_dirty);
  /* a corrupt one: empty, the reason */
  CHECK(sc_focusmap_load(&g_focusmap, "garbage\n", 8, reason) ==
        SC_FOCUSMAP_CORRUPT);
  CHECK(strcmp(reason, "focusmap: the first line is not # focusmap 1") == 0);
  CHECK(sc_focusmap_get_status(&g_focusmap).cells == 0);
  /* longer than any map: corrupt (the caller read one byte too many) */
  memcpy(g_big, ONE, strlen(ONE));
  memset(g_big + strlen(ONE), '\n', sizeof g_big - strlen(ONE));
  CHECK(sc_focusmap_load(&g_focusmap, g_big, FT_FOCUSMAP_TEXT_MAX + 1,
                         reason) == SC_FOCUSMAP_CORRUPT);
  CHECK(strcmp(reason, "focusmap: longer than 98432 bytes") == 0);

  sc_focusmap_destroy(&g_focusmap);
  return TEST_DONE();
}
