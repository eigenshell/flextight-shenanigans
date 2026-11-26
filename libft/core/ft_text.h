/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Small text helpers for libft's parsers and writers: a bounded text
 * buffer, white space, and reading a number or a film word. Pure C99: no
 * allocation, no stdio and no locale, so they also run in the browser
 * (WASM) and pass libft/test/purity.sh; ft_append_format, which formats
 * with vsnprintf, is ft.c's. */
#ifndef FT_TEXT_H
#define FT_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* Text going into a caller's buffer: length counts every byte asked
 * for; the buffer keeps what fits and stays NUL-terminated. Start one
 * with {.text = text, .capacity = capacity, .length = 0}. */
typedef struct ft_text_buffer {
  /* the caller's buffer; may be NULL when capacity is 0 */
  char* text;
  /* bytes available in text, the NUL included */
  size_t capacity;
  /* bytes the whole text needs so far (more than fit when cut short) */
  size_t length;
} ft_text_buffer;

/* Append text (NUL-terminated) to buffer. What does not fit is counted
 * in buffer->length but not written; text stays NUL-terminated whenever
 * capacity is at least 1. */
void ft_append_text(ft_text_buffer* buffer, const char* text);

/* Append a whole number in decimal ("-42"), as ft_append_text. Written
 * by hand, not printf, so it is the same in every locale and libc. */
void ft_append_integer(ft_text_buffer* buffer, int64_t value);

/* Whether character is white space: the same characters as isspace in
 * the C locale (space, \t, \r, \n, \f, \v), without the locale. */
bool ft_is_space(char character);

/* Whether text (NUL-terminated) holds nothing but white space. */
bool ft_is_blank(const char* text);

/* Cut white space from both ends of text, in place: NULs are written
 * over the white space at the end. Returns the first character that is
 * not white space (inside text). */
char* ft_trim(char* text);

/* The first character in text (NUL-terminated) that is character, or
 * NULL when there is none. strchr's job; strchr is not on the purity list
 * (libft/test/purity.sh). */
char* ft_find_character(char* text, char character);

/* Read one finite decimal number (strtod) with nothing after it but white
 * space. Returns true and fills *value; false when text is not such a
 * number (*value may still have been written). */
bool ft_parse_number(const char* text, double* value);

/* Read a film word: "negative" or "slide", nothing else. Returns true
 * and fills *film; false leaves it. */
bool ft_parse_film(const char* text, ft_film* film);

/* printf onto the end of buffer, kept as ft_append_text keeps text: what
 * does not fit is counted in buffer->length but not written. In ft.c,
 * the one scanner unit that may call vsnprintf (purity_scanner.sh). */
#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
void ft_append_format(ft_text_buffer* buffer, const char* format, ...);

#endif
