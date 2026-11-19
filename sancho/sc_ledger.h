/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_LEDGER_H
#define SC_LEDGER_H

/* The ledger of past scans: one text line per ended task and one per
 * ended job, the last SC_LEDGER_LINES of them. Sancho formats and bounds
 * it; where it lives (ledger.txt) is the caller's: every change hands
 * the whole text to a store function. Lines are key=value pairs:
 *
 *   task id=7 time=1763038800 strip=webtest kind=share name=w03
 *     x=1200 y=38500 w=24600 h=37000 ppi=3200 bin=1 offset=-1180
 *     sweep=-500,0,500 lines=4661 ms=812345 result=done
 *     [reason="..."] [stats="..."]          (all on one line)
 *   job strip=webtest done=2 of=6 result=interrupted
 *   file task=7 time=1763380800 strip=webtest frame=3
 *     file=webtest/03.dng result=written bytes=4194304
 *     [reason="..."]                        (all on one line)
 *
 * A preview has no window keys; offset only when the window was
 * scanned; sweep only when focus crops were. A file line is the page's
 * report of one file it wrote, or failed to write, for a frame
 * (one-scan-path spec: the ledger). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_thread.h"

/* lines kept */
#define SC_LEDGER_LINES 256
/* the longest line, NUL included */
#define SC_LEDGER_LINE_MAX 512
/* the longest stats text, NUL included */
#define SC_LEDGER_STATS_MAX 160
/* the most sweep offsets on a line (sc_queue's 8-crop cap) */
#define SC_LEDGER_SWEEP_MAX 8
/* stats held for tasks whose line is not written yet (the oldest goes) */
#define SC_LEDGER_PENDING_MAX 8

/* Receives the whole ledger after a change: length bytes of lines, each
 * ending in '\n' (text[length] is the NUL). Returns 0 when it was
 * stored, -1 when not (sc_ledger_is_store_failed then says so until a
 * later store works). Called with the ledger's
 * lock held, and when the ledger is sc_queue's also with the queue's
 * lock held: it must not call any sc_ledger_* or sc_queue_* function
 * (the locks do not nest: that deadlocks), and must not block for long
 * (a slow disk write stalls the executor and every HTTP request). */
typedef int32_t sc_ledger_store(void* context, const char* text, size_t length);

/* One ended task, as its line records it. */
typedef struct sc_ledger_task {
  /* the task's id */
  uint32_t id;
  /* when it ended: seconds since 1970 (the caller's clock) */
  int64_t time_seconds;
  /* the strip and the task's name (no spaces) */
  const char* strip;
  const char* name;
  /* "preview", "share" or "focus" */
  const char* kind;
  /* true: x, y, w, h, ppi and bin are written */
  bool has_window;
  /* the window: um, ppi, bin as posted */
  int32_t x_um, y_um, w_um, h_um, ppi, bin;
  /* true: the window was scanned at offset */
  bool has_offset;
  /* the focus offset the window was scanned at */
  int64_t offset;
  /* the focus crops' offsets, in scan order */
  int64_t sweep[SC_LEDGER_SWEEP_MAX];
  /* how many of sweep count */
  uint32_t sweep_count;
  /* image lines kept by the window (or preview) scan */
  int64_t lines;
  /* from start to end */
  uint32_t duration_ms;
  /* "done", "failed" or "stopped" */
  const char* result;
  /* why, for failed and stopped; NULL or "": none */
  const char* reason;
} sc_ledger_task;

/* One file the page wrote, or failed to write, for a frame. */
typedef struct sc_ledger_file {
  /* the window task the frame was scanned in; 0: not known */
  uint32_t task_id;
  /* when the page reported it: seconds since 1970 (the caller's clock) */
  int64_t time_seconds;
  /* the strip (no spaces) */
  const char* strip;
  /* the frame's number */
  uint32_t frame;
  /* the file below the output folder ("webtest/03.dng"; no spaces) */
  const char* file;
  /* "written" or "failed" */
  const char* result;
  /* the file's bytes (0 when it failed) */
  uint64_t bytes;
  /* why it failed; NULL or "": none */
  const char* reason;
} sc_ledger_file;

/* Stats that came before their task's line. */
typedef struct sc_ledger_pending {
  /* holds stats */
  bool is_used;
  /* the task they belong to */
  uint32_t id;
  /* when they came (the oldest is dropped first) */
  uint64_t order;
  /* the stats text, checked */
  char stats[SC_LEDGER_STATS_MAX];
} sc_ledger_pending;

/* The ledger. Its functions take its lock: the executor and the HTTP
 * threads may use it at once. */
typedef struct sc_ledger {
  /* the lines, oldest at first, without '\n' */
  char lines[SC_LEDGER_LINES][SC_LEDGER_LINE_MAX];
  /* where the oldest line is, and how many there are */
  uint32_t first, count;
  /* the largest task id loaded or added (never lowered when its line is
   * dropped); 0: none */
  uint32_t last_task_id;
  /* stats waiting for their task's line */
  sc_ledger_pending pending[SC_LEDGER_PENDING_MAX];
  /* counts held stats (their order) */
  uint64_t pending_count;
  /* the text handed to store: every line at its longest, and the NUL */
  char text[SC_LEDGER_LINES * SC_LEDGER_LINE_MAX + 1];
  /* told after every change; NULL: nowhere */
  sc_ledger_store* store;
  /* handed to store */
  void* store_context;
  /* the last store failed (cleared by the next that works) */
  bool is_store_failed;
  /* guards everything above */
  sc_lock lock;
} sc_ledger;

/* What sc_ledger_add_stats did. */
typedef enum {
  /* attached */
  SC_STATS_ADDED,
  /* no line for that task id, and the id is not above the newest task
   * id: the task is gone from the ledger, or never ran */
  SC_STATS_UNKNOWN,
  /* no line yet, the id is above the newest task id (it still runs):
   * held and attached when its line is written (SC_LEDGER_PENDING_MAX
   * held at most, the oldest dropped) */
  SC_STATS_PENDING,
  /* the line has its stats already, or they are held (once only) */
  SC_STATS_ALREADY,
  /* empty, too long, or a '"' or control character in it */
  SC_STATS_BAD,
  /* attached in memory, but the store failed (sc_ledger_is_store_failed) */
  SC_STATS_NOT_STORED
} sc_stats_result;

/* An empty ledger that hands every change to store (NULL: none). */
void sc_ledger_init(sc_ledger* ledger, sc_ledger_store* store,
                    void* store_context);

/* Frees what sc_ledger_init took. */
void sc_ledger_destroy(sc_ledger* ledger);

/* Loads a stored ledger (ledger.txt at start-up): its last
 * SC_LEDGER_LINES lines; a line too long, or the last one without its
 * '\n', is dropped. Calls no store. Returns the lines kept. Load it
 * before sc_queue_init: the queue's ids start above
 * sc_ledger_last_task_id. */
uint32_t sc_ledger_load(sc_ledger* ledger, const char* text, size_t length);

/* Adds an ended task's line (dropping the oldest past SC_LEDGER_LINES),
 * with its held stats if any (a line that would not fit with them is
 * written without them), and stores. 0, or -1 when the line would not
 * fit (nothing changed) or the store failed (the line is kept in memory;
 * sc_ledger_is_store_failed). */
int32_t sc_ledger_add_task(sc_ledger* ledger, const sc_ledger_task* task);

/* Adds "job strip=<strip> done=<done> of=<of> result=<result>" and
 * stores. 0, or -1 when it would not fit (nothing changed) or the store
 * failed (the line is kept in memory). */
int32_t sc_ledger_add_job(sc_ledger* ledger, const char* strip, uint32_t done,
                          uint32_t of, const char* result);

/* Adds "file task=<id> time=<t> strip=<s> frame=<n> file=<f>
 * result=<r> bytes=<b> [reason="..."]" and stores. 0, or -1 when a
 * value is empty or holds a space, '"' or control character, the line
 * would not fit (nothing changed), or the store failed (the line is kept
 * in memory). A file line moves no task id. */
int32_t sc_ledger_add_file(sc_ledger* ledger, const sc_ledger_file* file);

/* Appends stats="<stats>" to task id's line, once, and stores; holds
 * them (SC_STATS_PENDING, nothing stored) when the line is not written
 * yet. */
sc_stats_result sc_ledger_add_stats(sc_ledger* ledger, uint32_t id,
                                    const char* stats);

/* true when the last store failed (a later one that works clears it). */
bool sc_ledger_is_store_failed(sc_ledger* ledger);

/* The largest task id the ledger has seen (loaded or added); 0: none. */
uint32_t sc_ledger_last_task_id(sc_ledger* ledger);

/* Copies the ledger's text (lines ending in '\n') into text, NUL
 * terminated when capacity > 0. Returns the length it needs (>=
 * capacity: cut short). */
size_t sc_ledger_text(sc_ledger* ledger, char* text, size_t capacity);

#endif
