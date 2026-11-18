/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_text.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

void ft_append_text(ft_text_buffer* buffer, const char* text) {
  for(; *text != '\0'; text++, buffer->length++) {
    if(buffer->length + 1 < buffer->capacity) {
      buffer->text[buffer->length] = *text;
    }
  }
  if(buffer->capacity > 0) {
    size_t end =
      buffer->length < buffer->capacity ? buffer->length : buffer->capacity - 1;
    buffer->text[end] = '\0';
  }
}

bool ft_is_space(char character) {
  return character == ' ' ||
         character == '\t' ||
         character == '\r' ||
         character == '\n' ||
         character == '\f' ||
         character == '\v';
}

bool ft_is_blank(const char* text) {
  while(ft_is_space(*text)) text++;
  return *text == '\0';
}

char* ft_trim(char* text) {
  while(ft_is_space(*text)) text++;
  size_t length = strlen(text);
  while(length > 0 && ft_is_space(text[length - 1])) {
    length--;
    text[length] = '\0';
  }
  return text;
}

char* ft_find_character(char* text, char character) {
  for(; *text != '\0'; text++) {
    if(*text == character) return text;
  }
  return NULL;
}

bool ft_parse_number(const char* text, double* value) {
  char* end;
  *value = strtod(text, &end);
  return end != text && ft_is_blank(end) && isfinite(*value);
}
