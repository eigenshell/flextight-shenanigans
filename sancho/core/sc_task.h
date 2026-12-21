/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_TASK_H
#define SC_TASK_H

#include <stdbool.h>

#define SC_TASK_NAME_MAX 64

typedef enum { SC_TASK_PREVIEW, SC_TASK_SCAN } sc_task_kind;

typedef enum {
  SC_TASK_QUEUED,
  SC_TASK_RUNNING,
  SC_TASK_WAITING,
  SC_TASK_DONE,
  SC_TASK_FAILED,
  SC_TASK_STOPPED
} sc_task_state;

typedef enum {
  SC_END_NONE,
  SC_END_DELETED,
  SC_END_JOB_ENDED,
  SC_END_QUEUE_STOPPED,
  SC_END_NO_ANSWER,
  SC_END_SCAN_FAILED,
  SC_END_REFUSED,
  SC_END_OUTPUT,
  SC_END_PAGE_FELL_BEHIND,
  SC_END_INVALID_HOLDER_DEFINITION,
  SC_END_UNRECOGNIZED_HOLDER,
  SC_END_RESOLUTION_NOT_SUPPORTED_BY_DETECTED_HOLDER
} sc_end_reason;

bool sc_is_name_ok(const char* name);

bool sc_task_is_ended(sc_task_state state);

const char* sc_task_kind_word(sc_task_kind kind);

const char* sc_task_state_word(sc_task_state state);

const char* sc_end_reason_word(sc_end_reason reason);

#endif
