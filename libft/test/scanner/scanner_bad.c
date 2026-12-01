/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int scanner_bad_format(char* text, size_t size, const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int length = vsnprintf(text, size, format, arguments);
  va_end(arguments);
  return length;
}

int scanner_bad(const char* path, const char* text) {
  int value = 0;
  if(sscanf(text, "%d", &value) != 1) exit(1);
  FILE* file = fopen(path, "wb");
  if(file != NULL) {
    fprintf(file, "%d %ld\n", value, (long)time(NULL));
    fclose(file);
  }
  return value;
}

void* scanner_bad_allocate(size_t size) { return malloc(size); }
void* scanner_bad_allocate_zeroed(size_t count) { return calloc(count, 1); }
void* scanner_bad_resize(void* memory, size_t size) {
  return realloc(memory, size);
}
void scanner_bad_release(void* memory) { free(memory); }
