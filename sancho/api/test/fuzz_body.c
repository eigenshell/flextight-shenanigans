/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_require.h"
#include "sc_body.h"

typedef enum { BODY_TASK, BODY_FOCUS, BODY_CHANNEL, BODY_KINDS } body_kind;

static void check_reason(int32_t result, const char* reason) {
  if(result == 0) return;
  fuzz_require(is_text_ended_within(reason, SC_BODY_REASON_MAX),
               "a refusal's reason ends inside its buffer");
}

static void parse_task(const char* text, size_t length) {
  sc_task task;
  char reason[SC_BODY_REASON_MAX];
  memset(&task, 0, sizeof task);
  memset(reason, 0, sizeof reason);
  int32_t result = sc_body_parse_task(text, length, &task, reason);
  check_reason(result, reason);
  if(result != 0) return;
  fuzz_require(is_text_ended_within(task.strip_label, sizeof task.strip_label),
               "a task's strip label ends inside its buffer");
  fuzz_require(is_text_ended_within(task.name, sizeof task.name),
               "a task's name ends inside its buffer");
  fuzz_require(is_text_ended_within(task.frames, sizeof task.frames),
               "a task's frames end inside their buffer");
}

static void parse_focus(const char* text, size_t length) {
  sc_focus focus;
  char reason[SC_BODY_REASON_MAX];
  memset(&focus, 0, sizeof focus);
  memset(reason, 0, sizeof reason);
  check_reason(sc_body_parse_focus(text, length, &focus, reason), reason);
}

static void parse_channel(const char* text, size_t length) {
  char channel[SC_BODY_CHANNEL_MAX];
  char reason[SC_BODY_REASON_MAX];
  memset(channel, 0, sizeof channel);
  memset(reason, 0, sizeof reason);
  int32_t result = sc_body_parse_channel(text, length, channel, reason);
  check_reason(result, reason);
  if(result != 0) return;
  fuzz_require(is_text_ended_within(channel, sizeof channel),
               "a channel ends inside its buffer");
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size == 0) return 0;
  const char* text = (const char*)data + 1;
  size_t length = size - 1;
  switch((body_kind)(data[0] % BODY_KINDS)) {
    case BODY_TASK:
      parse_task(text, length);
      break;
    case BODY_FOCUS:
      parse_focus(text, length);
      break;
    case BODY_CHANNEL:
      parse_channel(text, length);
      break;
    case BODY_KINDS:
      break;
  }
  return 0;
}
