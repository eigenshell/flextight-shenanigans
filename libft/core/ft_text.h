/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Small text helpers for libft's parsers and writers: a bounded text
 * buffer, white space, and reading a number. Pure C99: no allocation, no
 * stdio and no locale, so they also run in the browser (WASM) and pass
 * libft/test/purity.sh. */
#ifndef FT_TEXT_H
#define FT_TEXT_H

#include <stdbool.h>
#include <stddef.h>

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

#endif
