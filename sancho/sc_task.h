/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_TASK_H
#define SC_TASK_H

/* A queue task's kinds, states and names, as words (sc_queue.h holds
 * the task itself). Pure: no scanner, no clock, so ftwebd's JSON and
 * its tests link it alone. */

#include <stdbool.h>

/* a strip or task name, NUL included: [A-Za-z0-9._-], not starting '.' */
#define SC_TASK_NAME_MAX 64

/* What a task scans. */
typedef enum {
  /* the whole holder, the standard preview; no window, no focus */
  SC_TASK_PREVIEW,
  /* a window: its frames' files are the page's (one-scan-path spec) */
  SC_TASK_SHARE
} sc_task_kind;

/* Where a task is. */
typedef enum {
  SC_TASK_QUEUED,
  SC_TASK_RUNNING,
  SC_TASK_WAITING,
  SC_TASK_DONE,
  SC_TASK_FAILED,
  SC_TASK_STOPPED
} sc_task_state;

/* 1..SC_TASK_NAME_MAX - 1 of [A-Za-z0-9._-], not starting with '.': a
 * strip's or a task's name (and a file's name in a strip folder). */
bool sc_is_name_ok(const char* name);

/* true for done, failed and stopped. */
bool sc_task_is_ended(sc_task_state state);

/* The kind as the snapshot and the ledger spell it ("preview",
 * "share"). */
const char* sc_task_kind_word(sc_task_kind kind);

/* The state as the snapshot and the ledger spell it ("queued",
 * "running", "waiting", "done", "failed", "stopped"). */
const char* sc_task_state_word(sc_task_state state);

#endif
