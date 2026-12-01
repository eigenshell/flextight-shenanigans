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

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
void ft_append_format(ft_text_buffer* buffer, const char* format, ...);

#endif
