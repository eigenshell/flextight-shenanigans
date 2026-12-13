/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_answer.h"
#include "qx_queue.h"

static const char* const CALLS[] = {
  "table",    "step",        "recover", "ledger", "winFiles", "spoolSweep",
  "undoTrim", "undoRefusal", "nearest", "post",   "redo",     "deleteRefusal",
};

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size < 1) return 0;
  ft_err error;
  memset(&error, 0, sizeof error);
  const char* call = CALLS[data[0] % (sizeof CALLS / sizeof *CALLS)];
  require_answer_is_json_or_a_reason(
    qx_queue(call, (const char*)data + 1, size - 1, &error), &error);
  return 0;
}
