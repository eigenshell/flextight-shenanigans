/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FOCUSMAP_H
#define SC_FOCUSMAP_H

/* The focus map in Sancho's RAM (notes/specs/2026-11-14-focus-map-design.md
 * 8; the holder + bucket offsets and edge histories of
 * 2026-11-16-focus-trust-design.md, the focus search's peaks of
 * 2026-11-25-focus-search-design.md). The page PUTs changed lines: they merge
 * here (all lines or none) and mark the map dirty. The caller's store function
 * writes it whole, only when flushed (a job's end, a clean stop), never
 * per sweep. No file paths here; where it lives (focusmap.txt) is the
 * caller's. The page does every decision; Sancho
 * only keeps and serves the map. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focusmap.h"
#include "sc_thread.h"

/* why a merge or load was refused, NUL included (ft_err's message) */
#define SC_FOCUSMAP_REASON_MAX 200

/* Receives the whole map's text (text[length] is the NUL). 0 when
 * stored, -1 when not (the map stays dirty). Called with the map's lock
 * held: it must not call any sc_focusmap_* function. */
typedef int32_t sc_focusmap_store(void* context, const char* text,
                                  size_t length);

/* How the map started (sc_focusmap_load). */
typedef enum sc_focusmap_origin {
  /* no file: an empty map */
  SC_FOCUSMAP_MISSING,
  /* the file, read */
  SC_FOCUSMAP_LOADED,
  /* the file did not read: an empty map (the caller keeps the file
   * aside, or the next store destroys it) */
  SC_FOCUSMAP_CORRUPT
} sc_focusmap_origin;

/* What the page is told (GET /api/focusmap/status). */
typedef struct sc_focusmap_status {
  sc_focusmap_origin origin;
  /* holder + bucket records in RAM */
  uint32_t records;
  /* changed since the last store */
  bool is_dirty;
  /* the last store failed (cleared by the next that works) */
  bool is_store_failed;
} sc_focusmap_status;

/* The map. The caller owns the struct (static storage is fine). */
typedef struct sc_focusmap {
  ft_focusmap map;
  sc_focusmap_origin origin;
  bool is_dirty;
  bool is_store_failed;
  /* the text handed to store */
  char text[FT_FOCUSMAP_TEXT_MAX];
  /* told on a flush; NULL: nowhere (a flush only clears dirty) */
  sc_focusmap_store* store;
  void* store_context;
  /* guards everything above */
  sc_lock lock;
} sc_focusmap;

/* An empty, clean map that stores through store. */
void sc_focusmap_init(sc_focusmap* focusmap, sc_focusmap_store* store,
                      void* store_context);

/* Frees what sc_focusmap_init took. */
void sc_focusmap_destroy(sc_focusmap* focusmap);

/* Loads the stored map (at start-up); text NULL: there was none. A text
 * longer than FT_FOCUSMAP_TEXT_MAX is corrupt (read one byte more to
 * see it). Clean afterwards (an old file's cell lines are dropped, the
 * file keeps them until the next store). Returns the origin; corrupt:
 * reason filled, the map empty. */
sc_focusmap_origin sc_focusmap_load(sc_focusmap* focusmap, const char* text,
                                    size_t length,
                                    char reason[SC_FOCUSMAP_REASON_MAX]);

/* Merges a PUT body (ft_merge_focusmap); dirty when a record changed.
 * Not FT_FOCUSMAP_OK: reason filled, nothing changed. */
ft_focusmap_result sc_focusmap_merge(sc_focusmap* focusmap, const char* text,
                                     size_t length, uint32_t* changed,
                                     char reason[SC_FOCUSMAP_REASON_MAX]);

/* Stores the map when dirty. 0: stored, or nothing to store; -1: the
 * store failed (still dirty; is_store_failed until one works). */
int32_t sc_focusmap_flush(sc_focusmap* focusmap);

/* The map's text into text (ft_format_focusmap); the length it needs. */
size_t sc_focusmap_text(sc_focusmap* focusmap, char* text, size_t capacity);

/* Origin, records, dirty, store failed. */
sc_focusmap_status sc_focusmap_get_status(sc_focusmap* focusmap);

#endif
