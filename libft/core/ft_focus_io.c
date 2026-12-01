/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focus_io.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ft_focus_text.h"
#include "ft_stream_io.h"

int32_t ft_read_lens(ft_lens* lens, FILE* file, ft_err* error) {
  size_t length;
  char* text = ft_read_whole_stream(file, &length);
  if(text == NULL) return ft_fail(error, "focus file: out of memory");
  int32_t result = ft_parse_lens(lens, text, length, error);
  free(text);
  return result;
}
