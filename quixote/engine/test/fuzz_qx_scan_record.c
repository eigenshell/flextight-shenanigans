/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fuzz_require.h"
#include "qx_json.h"
#include "qx_scan_record.h"

typedef enum {
  RECORD_DECODE,
  RECORD_PRINT_READ,
  RECORD_CHANGE,
  RECORD_OUT,
  RECORD_NEW,
  RECORD_KINDS
} record_call;

static void require_answer_is_json_or_a_reason(char* answer,
                                               const ft_err* error) {
  if(answer == NULL) {
    fuzz_require(error->message[0] != 0, "a refused record says why");
    return;
  }
  ft_err parse_error;
  memset(&parse_error, 0, sizeof parse_error);
  qx_json* parsed = qx_json_parse(answer, strlen(answer), &parse_error);
  fuzz_require(parsed != NULL, "every scan.json answer is valid JSON");
  qx_json_free(parsed);
  free(answer);
}

static void read_print(const char* text, size_t length) {
  qx_scan_record_print print;
  memset(&print, 0, sizeof print);
  ft_err error;
  memset(&error, 0, sizeof error);
  if(qx_scan_record_print_read(text, length, &print, &error) != 0) {
    fuzz_require(error.message[0] != 0, "a refused print says why");
    return;
  }
  fuzz_require(print.stock != NULL, "a read print names its stock");
  fuzz_require(print.frame_count == 0 || print.frames != NULL,
               "a read print's frames are there to read");
  qx_scan_record_print_free(&print);
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size < 2) return 0;
  const char* text = (const char*)data + 2;
  size_t length = size - 2;
  size_t split = length == 0 ? 0 : data[1] % (length + 1);
  ft_err error;
  memset(&error, 0, sizeof error);
  switch((record_call)(data[0] % RECORD_KINDS)) {
    case RECORD_DECODE:
      require_answer_is_json_or_a_reason(
        qx_scan_record_decode(text, length, &error), &error);
      break;
    case RECORD_PRINT_READ:
      read_print(text, length);
      break;
    case RECORD_CHANGE:
      require_answer_is_json_or_a_reason(
        qx_scan_record_change(text, split, text + split, length - split,
                              &error),
        &error);
      break;
    case RECORD_OUT:
      require_answer_is_json_or_a_reason(
        qx_scan_record_out(text, length, &error), &error);
      break;
    case RECORD_NEW:
      require_answer_is_json_or_a_reason(
        qx_scan_record_new(text, length, "fuzz", &error), &error);
      break;
    case RECORD_KINDS:
      break;
  }
  return 0;
}
