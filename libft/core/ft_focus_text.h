/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_TEXT_H
#define FT_FOCUS_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"

#define FT_MOTOR_POSITIONS_SLOT_COUNT 20
#define FT_MOTOR_POSITIONS_INFO_COUNT 6
#define FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS 10

typedef enum ft_motor_positions_column {
  FT_MOTOR_POSITIONS_CCD,
  FT_MOTOR_POSITIONS_OPTIC,
  FT_MOTOR_POSITIONS_DRUM,
  FT_MOTOR_POSITIONS_COLUMN_COUNT
} ft_motor_positions_column;

typedef struct ft_kept_motor_positions {
  bool has_slot[FT_MOTOR_POSITIONS_SLOT_COUNT];
  int32_t slot_ccd_optic_drum_steps[FT_MOTOR_POSITIONS_SLOT_COUNT]
                                   [FT_MOTOR_POSITIONS_COLUMN_COUNT];
  bool has_info[FT_MOTOR_POSITIONS_INFO_COUNT];
  char info[FT_MOTOR_POSITIONS_INFO_COUNT]
           [FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS + 1];
} ft_kept_motor_positions;

int32_t ft_parse_lens_and_kept_motor_positions(ft_lens* lens,
                                               ft_kept_motor_positions* kept,
                                               const char* focus_file_text,
                                               size_t focus_file_length_bytes,
                                               ft_err* error);

int32_t ft_parse_lens(ft_lens* lens, const char* focus_file_text,
                      size_t focus_file_length_bytes, ft_err* error);

#endif
