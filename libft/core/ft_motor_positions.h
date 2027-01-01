/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_MOTOR_POSITIONS_H
#define FT_MOTOR_POSITIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus_text.h"
#include "ft_motor_positions_page.h"

#define FT_MOTOR_POSITIONS_FOCUS_TXT_CAPACITY 8192

typedef struct ft_motor_positions_import {
  char focus_txt[FT_MOTOR_POSITIONS_FOCUS_TXT_CAPACITY];
  char scanner_id_or_empty[FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS + 1];
  bool carries_focusmap;
} ft_motor_positions_import;

int32_t ft_import_motor_positions(const char* motor_positions_file_text,
                                  size_t file_length_bytes,
                                  ft_motor_positions_import* import,
                                  char* carried_focusmap_text,
                                  size_t carried_focusmap_capacity,
                                  ft_err* error);

#define FT_FOCUS_TXT_OF_SCANNERS_POSITIONS_START "# motor positions in scanner "

int32_t ft_make_focus_txt_of_motor_positions_page(
  const ft_motor_positions_page* page, char* focus_txt, size_t capacity,
  size_t* length_bytes, ft_err* error);

typedef struct ft_motor_positions_export_input {
  const char* focus_txt;
  size_t focus_txt_length_bytes;
  const char* focusmap_text;
  size_t focusmap_length_bytes;
  const char* scanner_id_or_empty;
  size_t scanner_id_length_bytes;
} ft_motor_positions_export_input;

typedef struct ft_motor_positions_export {
  size_t file_length_bytes;
  char scanner_id_or_empty[FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS + 1];
} ft_motor_positions_export;

size_t ft_motor_positions_export_capacity(size_t focus_txt_length_bytes,
                                          size_t focusmap_length_bytes);

int32_t ft_export_motor_positions(const ft_motor_positions_export_input* input,
                                  char* file_text, size_t capacity,
                                  ft_motor_positions_export* exported,
                                  ft_err* error);

#endif
