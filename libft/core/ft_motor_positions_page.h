/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_MOTOR_POSITIONS_PAGE_H
#define FT_MOTOR_POSITIONS_PAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_scanner_mark.h"

#define FT_MOTOR_POSITIONS_SLOT_COUNT 20
#define FT_MOTOR_POSITIONS_CCD_CENTRE_SLOT 15

typedef enum ft_motor_positions_column {
  FT_MOTOR_POSITIONS_CCD,
  FT_MOTOR_POSITIONS_OPTIC,
  FT_MOTOR_POSITIONS_DRUM,
  FT_MOTOR_POSITIONS_COLUMN_COUNT
} ft_motor_positions_column;

#define FT_MOTOR_POSITIONS_PAGE_BYTES 0x222

typedef struct ft_motor_positions_page {
  int32_t slot_ccd_optic_drum_steps[FT_MOTOR_POSITIONS_SLOT_COUNT]
                                   [FT_MOTOR_POSITIONS_COLUMN_COUNT];
  bool has_slot[FT_MOTOR_POSITIONS_SLOT_COUNT];
  char scanner_id[FT_SCANNER_ID_BYTES + 1];
} ft_motor_positions_page;

bool ft_read_motor_positions_page(const uint8_t* page, size_t length_bytes,
                                  ft_motor_positions_page* read);

#endif
