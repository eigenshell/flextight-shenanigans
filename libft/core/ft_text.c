/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_text.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define INT64_DIGITS_SIGN_AND_NUL_FIT_IN_BYTES 24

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

static uint64_t magnitude_without_overflow(int64_t value) {
  return value < 0 ? 0u - (uint64_t)value : (uint64_t)value;
}

void ft_append_integer(ft_text_buffer* buffer, int64_t value) {
  char out[INT64_DIGITS_SIGN_AND_NUL_FIT_IN_BYTES];
  size_t start = sizeof out - 1;
  out[start] = '\0';
  uint64_t magnitude = magnitude_without_overflow(value);
  do {
    start--;
    out[start] = (char)('0' + magnitude % 10);
    magnitude /= 10;
  } while(magnitude != 0);
  if(value < 0) {
    start--;
    out[start] = '-';
  }
  ft_append_text(buffer, out + start);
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

char* ft_trim(char* text_trimmed_in_place) {
  char* text = text_trimmed_in_place;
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

bool ft_parse_film(const char* text, ft_film* film) {
  if(strcmp(text, "negative") == 0) {
    *film = FT_FILM_NEGATIVE;
    return true;
  }
  if(strcmp(text, "slide") == 0) {
    *film = FT_FILM_SLIDE;
    return true;
  }
  return false;
}
