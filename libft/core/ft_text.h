/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_TEXT_H
#define FT_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

typedef struct ft_text_buffer {
  char* text;
  size_t capacity;
  size_t length;
} ft_text_buffer;

void ft_append_text(ft_text_buffer* buffer, const char* text);

void ft_append_integer(ft_text_buffer* buffer, int64_t value);

bool ft_is_space(char character);

bool ft_is_blank(const char* text);

char* ft_trim(char* text_trimmed_in_place);

bool ft_parse_number(const char* text, double* value);

bool ft_parse_film(const char* text, ft_film* film);

const char* ft_skip_spaces(const char* text);

const char* ft_after_number_or_null(const char* text, double* value);

const char* ft_after_unsigned_or_null(const char* text, unsigned* value);

const char* ft_after_word_or_null(const char* text, char* word,
                                  size_t word_capacity);

bool ft_is_the_end(const char* text_or_null);

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
void ft_append_format(ft_text_buffer* buffer, const char* format, ...);

#endif
