/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_stream_io.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define FIRST_CAPACITY_BYTES 16384

char* ft_read_whole_stream(FILE* file, size_t* length_bytes) {
  char* text = NULL;
  size_t capacity = 0;
  size_t bytes_read;
  *length_bytes = 0;
  do {
    if(*length_bytes == capacity) {
      capacity = capacity > 0 ? 2 * capacity : FIRST_CAPACITY_BYTES;
      char* bigger = realloc(text, capacity);
      if(bigger == NULL) {
        free(text);
        return NULL;
      }
      text = bigger;
    }
    bytes_read = fread(text + *length_bytes, 1, capacity - *length_bytes, file);
    *length_bytes += bytes_read;
  } while(bytes_read > 0);
  return text;
}
