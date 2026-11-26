/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The focus curve file (focus.txt) through a stream. ft_focus_text.c
 * (ft_parse_lens) also runs in the browser; this is for the command line
 * tools. ft_read_whole_stream lives here, not in a unit of its own: ft
 * and ftwebd link this unit already, so it adds no unit to them. */
#include "ft_focus_io.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ft_focus_text.h"

/* the read buffer's first size; it doubles when full */
#define FIRST_CAPACITY_BYTES 16384

char* ft_read_whole_stream(FILE* file, size_t* length) {
  char* text = NULL;
  size_t capacity = 0;
  size_t bytes_read;
  *length = 0;
  do {
    if(*length == capacity) {
      capacity = capacity > 0 ? 2 * capacity : FIRST_CAPACITY_BYTES;
      char* bigger = realloc(text, capacity);
      if(bigger == NULL) {
        free(text);
        return NULL;
      }
      text = bigger;
    }
    bytes_read = fread(text + *length, 1, capacity - *length, file);
    *length += bytes_read;
  } while(bytes_read > 0);
  return text;
}

int32_t ft_read_lens(ft_lens* lens, FILE* file, ft_err* error) {
  size_t length;
  char* text = ft_read_whole_stream(file, &length);
  if(text == NULL) return ft_fail(error, "focus file: out of memory");
  int32_t result = ft_parse_lens(lens, text, length, error);
  free(text);
  return result;
}
