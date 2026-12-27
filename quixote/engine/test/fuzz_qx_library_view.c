/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fuzz_answer.h"
#include "qx_library_view.h"

typedef char* view_call(const char* page_json, size_t page_json_bytes,
                        ft_err* error);

static view_call* const VIEWS[] = {
  qx_library_view_words,  qx_library_view_look,   qx_library_view_tiles,
  qx_library_view_frame,  qx_library_view_editor, qx_library_view_fit,
  qx_library_view_canvas, qx_library_view_merge,  qx_library_view_name,
  qx_library_view_cover,
};

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if(size < 1) return 0;
  ft_err error;
  memset(&error, 0, sizeof error);
  view_call* view = VIEWS[data[0] % (sizeof VIEWS / sizeof *VIEWS)];
  require_answer_is_json_or_a_reason(
    view((const char*)data + 1, size - 1, &error), &error);
  return 0;
}
