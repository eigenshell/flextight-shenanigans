/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_answer.h"
#include "qx_plan.h"

typedef enum {
  PLAN_DOFS,
  PLAN_TASK,
  PLAN_PROBE_STEP,
  PLAN_PROBE_CHECK,
  PLAN_SIZES,
  PLAN_SHARP,
  PLAN_KINDS
} plan_call;

static const int32_t JOB_FRAMES[] = {1, 2, 3, 12};

static void read_sizes(const char* text, size_t length) {
  qx_plan_sizes sizes;
  memset(&sizes, 0, sizeof sizes);
  ft_err error;
  memset(&error, 0, sizeof error);
  if(qx_plan_sizes_read(text, length, JOB_FRAMES,
                        sizeof JOB_FRAMES / sizeof *JOB_FRAMES, &sizes,
                        &error) != 0) {
    fuzz_require(error.message[0] != 0, "refused sizes say why");
    return;
  }
  qx_plan_sizes_free(&sizes);
}

static void read_sharp(const char* text, size_t length) {
  qx_plan_sharp sharp;
  memset(&sharp, 0, sizeof sharp);
  ft_err error;
  memset(&error, 0, sizeof error);
  if(qx_plan_sharp_read(text, length, &sharp, &error) != 0) {
    fuzz_require(error.message[0] != 0, "a refused sharpness says why");
    return;
  }
  qx_plan_sharp_free(&sharp);
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size < 2) return 0;
  const char* text = (const char*)data + 2;
  size_t length = size - 2;
  ft_err error;
  memset(&error, 0, sizeof error);
  switch((plan_call)(data[0] % PLAN_KINDS)) {
    case PLAN_DOFS:
      require_answer_is_json_or_a_reason(qx_plan_dofs(text, length, &error),
                                         &error);
      break;
    case PLAN_TASK:
      require_answer_is_json_or_a_reason(qx_plan_task(text, length, &error),
                                         &error);
      break;
    case PLAN_PROBE_STEP:
      require_answer_is_json_or_a_reason(
        qx_plan_probe_step(text, length, &error), &error);
      break;
    case PLAN_PROBE_CHECK:
      require_answer_is_json_or_a_reason(
        qx_plan_probe_check((double)data[1] / 255, text, length, &error),
        &error);
      break;
    case PLAN_SIZES:
      read_sizes(text, length);
      break;
    case PLAN_SHARP:
      read_sharp(text, length);
      break;
    case PLAN_KINDS:
      break;
  }
  return 0;
}
