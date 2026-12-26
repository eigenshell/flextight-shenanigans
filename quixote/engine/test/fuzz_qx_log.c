/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_require.h"
#include "qx_json.h"
#include "qx_log.h"

static void require_json(const uint8_t* text, size_t length) {
  ft_err error;
  memset(&error, 0, sizeof error);
  qx_json* parsed = qx_json_parse((const char*)text, length, &error);
  fuzz_require(parsed != NULL, "every answer is valid JSON");
  qx_json_free(parsed);
}

static void require_every_line_is_json(const qx_out* lines) {
  size_t start = 0;
  for(size_t at = 0; at < lines->length; at++) {
    if(lines->bytes[at] != '\n') continue;
    require_json(lines->bytes + start, at - start);
    start = at + 1;
  }
  fuzz_require(start == lines->length, "every line ends with a newline");
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  ft_err error;
  qx_out lines = {NULL, 0, 0};
  qx_out index = {NULL, 0, 0};
  memset(&error, 0, sizeof error);
  if(qx_log_read(data, size, &lines, &error) != 0) {
    fuzz_require(error.message[0] != 0, "a refused log says why");
    return 0;
  }
  require_every_line_is_json(&lines);
  fuzz_require(qx_log_index(data, size, &index, &error) == 0,
               "a log that reads has an index");
  require_json(index.bytes, index.length);
  qx_out_free(&lines);
  qx_out_free(&index);
  return 0;
}
