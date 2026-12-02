/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fuzz_require.h"
#include "qx_json.h"

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  ft_err error;
  memset(&error, 0, sizeof error);
  qx_json* parsed = qx_json_parse((const char*)data, size, &error);
  if(parsed == NULL) {
    fuzz_require(error.message[0] != 0, "a refused text says why");
    return 0;
  }
  char* written = qx_json_to_text(parsed);
  fuzz_require(written != NULL, "a parsed value can be written");
  qx_json* reparsed = qx_json_parse(written, strlen(written), &error);
  fuzz_require(reparsed != NULL, "what the writer writes, the parser reads");
  char* rewritten = qx_json_to_text(reparsed);
  fuzz_require(rewritten != NULL && strcmp(written, rewritten) == 0,
               "writing a value read back from its own text is stable");
  free(rewritten);
  free(written);
  qx_json_free(reparsed);
  qx_json_free(parsed);
  return 0;
}
