/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_SCANNER_MARK_H
#define FT_SCANNER_MARK_H

#include <stdbool.h>
#include <stddef.h>

#define FT_SCANNER_ID_BYTES 10
#define FT_SCANNER_MARK_BYTES (sizeof "\n# scanner \n" + FT_SCANNER_ID_BYTES)

bool ft_is_scanner_mark(const char* line, size_t length,
                        char scanner_id_out[FT_SCANNER_ID_BYTES + 1]);

bool ft_find_scanner_mark(
  const char* text, size_t length,
  char scanner_id_or_empty_out[FT_SCANNER_ID_BYTES + 1]);

size_t ft_replace_scanner_mark(char* text_with_room_for_a_mark, size_t length,
                               const char* scanner_id_or_empty);

#endif
