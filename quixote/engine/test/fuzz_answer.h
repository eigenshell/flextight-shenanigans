/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FUZZ_ANSWER_H
#define FUZZ_ANSWER_H
#include <stdlib.h>
#include <string.h>

#include "fuzz_require.h"
#include "qx_json.h"

static inline void require_answer_is_json_or_a_reason(char* answer,
                                                      const ft_err* error) {
  if(answer == NULL) {
    fuzz_require(error->message[0] != 0, "a refused call says why");
    return;
  }
  ft_err parse_error;
  memset(&parse_error, 0, sizeof parse_error);
  qx_json* parsed = qx_json_parse(answer, strlen(answer), &parse_error);
  fuzz_require(parsed != NULL, "every answer is valid JSON");
  qx_json_free(parsed);
  free(answer);
}
#endif
