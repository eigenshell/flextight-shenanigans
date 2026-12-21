/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_task.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

bool sc_is_name_ok(const char* name) {
  if(memchr(name, 0, SC_TASK_NAME_MAX) == NULL) return false;
  size_t length = strlen(name);
  if(length == 0 || name[0] == '.') return false;
  for(size_t index = 0; index < length; index++) {
    char character = name[index];
    bool is_letter = (character >= 'a' && character <= 'z') ||
                     (character >= 'A' && character <= 'Z');
    bool is_digit = character >= '0' && character <= '9';
    bool is_mark = character == '.' || character == '_' || character == '-';
    if(is_letter == false && is_digit == false && is_mark == false) {
      return false;
    }
  }
  return true;
}

bool sc_task_is_ended(sc_task_state state) {
  switch(state) {
    case SC_TASK_QUEUED:
    case SC_TASK_RUNNING:
    case SC_TASK_WAITING:
      return false;
    case SC_TASK_DONE:
    case SC_TASK_FAILED:
    case SC_TASK_STOPPED:
      return true;
  }
  return true;
}

const char* sc_task_kind_word(sc_task_kind kind) {
  switch(kind) {
    case SC_TASK_PREVIEW:
      return "preview";
    case SC_TASK_SCAN:
      return "scan";
  }
  return "?";
}

const char* sc_task_state_word(sc_task_state state) {
  switch(state) {
    case SC_TASK_QUEUED:
      return "queued";
    case SC_TASK_RUNNING:
      return "running";
    case SC_TASK_WAITING:
      return "waiting";
    case SC_TASK_DONE:
      return "done";
    case SC_TASK_FAILED:
      return "failed";
    case SC_TASK_STOPPED:
      return "stopped";
  }
  return "?";
}

const char* sc_end_reason_word(sc_end_reason reason) {
  switch(reason) {
    case SC_END_NONE:
      return "";
    case SC_END_DELETED:
      return "deleted";
    case SC_END_JOB_ENDED:
      return "job ended";
    case SC_END_QUEUE_STOPPED:
      return "the scan server stopped";
    case SC_END_NO_ANSWER:
      return "focus was not found in time";
    case SC_END_SCAN_FAILED:
      return "scan failed";
    case SC_END_REFUSED:
      return "the scanner refused the scan";
    case SC_END_OUTPUT:
      return "could not save";
    case SC_END_PAGE_FELL_BEHIND:
      return "this computer fell behind the scanner";
    case SC_END_INVALID_HOLDER_DEFINITION:
      return "invalid holder definition";
    case SC_END_UNRECOGNIZED_HOLDER:
      return "unrecognized holder";
    case SC_END_RESOLUTION_NOT_SUPPORTED_BY_DETECTED_HOLDER:
      return "resolution not supported by detected holder, select lower ppi "
             "and try again";
  }
  return "?";
}
