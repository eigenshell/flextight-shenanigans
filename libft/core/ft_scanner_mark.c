/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_scanner_mark.h"

#include <string.h>

#include "ft_format.h"

#define MARK "# scanner "
#define MARK_LENGTH (sizeof MARK - 1)

static bool is_id_character(char character) {
  return (character >= '0' && character <= '9') ||
         (character >= 'A' && character <= 'Z') ||
         (character >= 'a' && character <= 'z');
}

bool ft_is_scanner_mark(const char* line, size_t length,
                        char scanner_id_out[FT_SCANNER_ID_BYTES + 1]) {
  size_t end = MARK_LENGTH + FT_SCANNER_ID_BYTES;
  if(length < end || memcmp(line, MARK, MARK_LENGTH) != 0) return false;
  for(size_t at = MARK_LENGTH; at < end; at++) {
    if(is_id_character(line[at]) == false) return false;
  }
  if(length > end && is_id_character(line[end])) return false;
  memcpy(scanner_id_out, line + MARK_LENGTH, FT_SCANNER_ID_BYTES);
  scanner_id_out[FT_SCANNER_ID_BYTES] = '\0';
  return true;
}

static size_t get_length_with_newline(const char* line, size_t left) {
  const char* newline = memchr(line, '\n', left);
  return newline == NULL ? left : (size_t)(newline - line) + 1;
}

bool ft_find_scanner_mark(
  const char* text, size_t length,
  char scanner_id_or_empty_out[FT_SCANNER_ID_BYTES + 1]) {
  scanner_id_or_empty_out[0] = '\0';
  for(size_t at = 0; at < length;) {
    size_t line_length = get_length_with_newline(text + at, length - at);
    ft_is_scanner_mark(text + at, line_length, scanner_id_or_empty_out);
    at += line_length;
  }
  return scanner_id_or_empty_out[0] != '\0';
}

static size_t remove_scanner_marks(char* text, size_t length) {
  char scanner_id[FT_SCANNER_ID_BYTES + 1];
  size_t kept = 0;
  for(size_t at = 0; at < length;) {
    size_t line_length = get_length_with_newline(text + at, length - at);
    if(ft_is_scanner_mark(text + at, line_length, scanner_id) == false) {
      memmove(text + kept, text + at, line_length);
      kept += line_length;
    }
    at += line_length;
  }
  return kept;
}

size_t ft_replace_scanner_mark(char* text_with_room_for_a_mark, size_t length,
                               const char* scanner_id_or_empty) {
  char* text = text_with_room_for_a_mark;
  length = remove_scanner_marks(text, length);
  if(scanner_id_or_empty[0] == '\0') return length;
  bool is_last_line_ended = length == 0 || text[length - 1] == '\n';
  ft_format(text + length, FT_SCANNER_MARK_BYTES, "%s" MARK "%s\n",
            is_last_line_ended ? "" : "\n", scanner_id_or_empty);
  return length + strlen(text + length);
}
