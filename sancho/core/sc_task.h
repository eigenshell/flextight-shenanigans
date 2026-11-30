/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_TASK_H
#define SC_TASK_H

/* A queue task's kinds, states, end reasons and names, as words
 * (sc_queue.h holds the task itself). Pure: no scanner, no clock, so
 * ftwebd's JSON and its tests link it alone. */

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

/* Why a task ended. The snapshot spells it (sc_end_reason_word); the
 * ledger keeps the number (one byte). */
typedef enum {
  /* done: no reason */
  SC_END_NONE,
  /* the page deleted it while it ran or waited */
  SC_END_DELETED,
  /* its job ended (the controller gone, a forced claim) */
  SC_END_JOB_ENDED,
  /* Sancho stopped while it ran or waited */
  SC_END_QUEUE_STOPPED,
  /* the page never answered its focus sweep */
  SC_END_NO_ANSWER,
  /* a scan of it failed */
  SC_END_SCAN_FAILED,
  /* sc_plan_window refused a scan of it when it ran */
  SC_END_REFUSED,
  /* its outputs did not open */
  SC_END_OUTPUT
} sc_end_reason;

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

/* The reason as the snapshot and the ledger spell it ("", "deleted",
 * "job ended", "queue stopped", "no focus answer", "scan failed",
 * "refused", "output: cannot open"). */
const char* sc_end_reason_word(sc_end_reason reason);

#endif
