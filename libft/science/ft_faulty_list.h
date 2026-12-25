/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FAULTY_LIST_H
#define FT_FAULTY_LIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_faulty_pixels.h"
#include "ft_geom.h"

#define FT_SCANNER_ID_BYTES 10
#define FT_FAULTY_LIST_BYTES_MAX 8172
#define FT_FAULTY_LIST_LOWEST_PIXEL FT_FAULTY_TABLE_PIXEL_AT_WINDOW_X_0
#define FT_FAULTY_LIST_HIGHEST_PIXEL \
  (FT_FAULTY_TABLE_PIXEL_AT_WINDOW_X_0 + FT_CCD_PIXELS_READ - 1)

typedef struct ft_faulty_list {
  char scanner_id_or_empty[FT_SCANNER_ID_BYTES + 1];
  ft_defects added;
  ft_defects ignored;
} ft_faulty_list;

typedef enum {
  FT_FAULTY_LIST_ADD,
  FT_FAULTY_LIST_REMOVE,
  FT_FAULTY_LIST_IGNORE
} ft_faulty_list_action;

typedef struct ft_faulty_list_change {
  ft_faulty_list_action action;
  int32_t ccd_pixel;
  uint8_t channel_bits;
} ft_faulty_list_change;

typedef struct ft_faulty_list_text {
  size_t length;
  char text[FT_FAULTY_LIST_BYTES_MAX + 1];
} ft_faulty_list_text;

int32_t ft_parse_faulty_list(const char* text, size_t length,
                             ft_faulty_list* list_out, ft_err* error);

bool ft_is_faulty_list_of_another_scanner(
  const ft_faulty_list* list, const char* connected_scanner_id_or_empty);

bool ft_is_faulty_list_without_its_scanner(const ft_faulty_list* list);

int32_t ft_change_faulty_list(const char* text, size_t length,
                              const char* connected_scanner_id_or_empty,
                              const ft_faulty_list_change* change,
                              ft_faulty_list_text* changed_out, ft_err* error);

#define FT_FAULTY_LIST_SCANNER_MARK_BYTES \
  (sizeof "\n# scanner \n" + FT_SCANNER_ID_BYTES)

size_t ft_append_scanner_to_faulty_list(
  const char* text, size_t length, const char* scanner_id,
  char* named_out_with_room_for_the_text_and_the_mark);

#endif
