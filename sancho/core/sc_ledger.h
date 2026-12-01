/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_LEDGER_H
#define SC_LEDGER_H

/* The ledger: the last SC_LEDGER_TASKS tasks that ended, one fixed
 * 16-byte record each, in RAM only (no file, no flash, no clock: the
 * RP2350 keeps none). Sancho stores no user data (the page's library
 * holds what was written, scans/<id>/scan.json); the ledger only lets a
 * page that comes back (a reload, another device taking over) see what
 * ended while it was away, so it can go on with the job: the frames not
 * written are queued again. More tasks ending with no page there push
 * the older records out: their results are unknown then, and the page
 * queues their frames again too. Task ids restart at 1 every run, so a
 * record names its run (boot) beside its id. */

#include <stdbool.h>
#include <stdint.h>

#include "sc_task.h"
#include "sc_thread.h"

/* ended tasks kept (the oldest goes first) */
#define SC_LEDGER_TASKS 4
/* flags: the window (or the preview) was scanned to its end: its data
 * ended whole (its END record went out) */
#define SC_LEDGER_WHOLE 0x01

/* One ended task, 16 bytes. */
typedef struct sc_ledger_record {
  /* the run the task ran in (ftwebd's random boot id) */
  uint32_t boot;
  /* the task's scan label (its strip) as sc_ledger_hash_label hashes
   * it: the page compares its own scan id's hash */
  uint32_t scan_hash;
  /* the task's id in that run, its low 16 bits (an id passes 65535
   * only after that many tasks in one run) */
  uint16_t id;
  /* the task's first frame (the page's frames: "3, 4" -> 3); 0: none
   * (a preview) */
  uint16_t frame;
  /* what it scanned: an sc_task_kind */
  uint8_t kind;
  /* how it ended: an sc_task_state (done, failed or stopped) */
  uint8_t result;
  /* why, for failed and stopped: an sc_end_reason (SC_END_NONE when
   * done) */
  uint8_t reason;
  /* SC_LEDGER_WHOLE, or 0 */
  uint8_t flags;
} sc_ledger_record;

/* The ledger. Its functions take its lock: the executor adds while the
 * HTTP threads read. */
typedef struct sc_ledger {
  /* the records, a ring: the oldest at first */
  sc_ledger_record records[SC_LEDGER_TASKS];
  /* where the oldest record is, and how many there are */
  uint32_t first, count;
  /* this run's id: every record added gets it */
  uint32_t boot;
  /* guards everything above */
  sc_lock lock;
} sc_ledger;

/* An empty ledger for the run boot (ftwebd's boot id). */
void sc_ledger_init(sc_ledger* ledger, uint32_t boot);

/* Frees what sc_ledger_init took. */
void sc_ledger_destroy(sc_ledger* ledger);

/* Adds an ended task's record (its boot set to the ledger's), dropping
 * the oldest when SC_LEDGER_TASKS are kept already. */
void sc_ledger_add(sc_ledger* ledger, const sc_ledger_record* record);

/* Copies the records, oldest first, into records. Returns how many
 * (0..SC_LEDGER_TASKS). */
uint32_t sc_ledger_read(sc_ledger* ledger,
                        sc_ledger_record records[SC_LEDGER_TASKS]);

/* A scan label's 32-bit FNV-1a hash (offset basis 2166136261, prime
 * 16777619, over its bytes), as the page hashes its scan id. */
uint32_t sc_ledger_hash_label(const char* label);

#endif
