/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_text.h"

#include <stdlib.h>

char* qx_write_into_new_text(qx_write_function* write, const void* context,
                             ft_err* error_or_null) {
  ft_text_buffer counting_pass = {NULL, 0, 0};
  if(write(context, &counting_pass, error_or_null) != 0) return NULL;
  char* text = malloc(counting_pass.length + 1);
  if(text == NULL) {
    ft_fail(error_or_null, "out of memory");
    return NULL;
  }
  ft_text_buffer filling_pass = {text, counting_pass.length + 1, 0};
  int32_t written = write(context, &filling_pass, error_or_null);
  if(written == 0 && filling_pass.length != counting_pass.length) {
    written = ft_fail(error_or_null, "a text changed while it was written");
  }
  if(written != 0) {
    free(text);
    return NULL;
  }
  text[filling_pass.length] = '\0';
  return text;
}
