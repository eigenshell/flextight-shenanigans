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

/* The first character in text (NUL-terminated) that is character, or
 * NULL when there is none. strchr's job; strchr is not on the purity list
 * (libft/test/purity.sh). */
char* ft_find_character(char* text, char character);

bool ft_parse_number(const char* text, double* value);

bool ft_parse_film(const char* text, ft_film* film);

/* printf onto the end of buffer, kept as ft_append_text keeps text: what
 * does not fit is counted in buffer->length but not written. In ft.c,
 * the one scanner unit that may call vsnprintf (purity_scanner.sh). */
#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
void ft_append_format(ft_text_buffer* buffer, const char* format, ...);

#endif
