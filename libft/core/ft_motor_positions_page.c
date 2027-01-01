/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_motor_positions_page.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SIGNATURE "IMACON    "
#define SIGNATURE_AT 0x2c
#define SCANNER_ID_AT 0x37
#define SLOTS_AT 0x42
#define NUMBER_BYTES 7
#define NUMBER_STRIDE (NUMBER_BYTES + 1)
#define SLOT_STRIDE (FT_MOTOR_POSITIONS_COLUMN_COUNT * NUMBER_STRIDE)

typedef char the_slots_end_the_page[SLOTS_AT + FT_MOTOR_POSITIONS_SLOT_COUNT *
                                                 SLOT_STRIDE ==
                                        FT_MOTOR_POSITIONS_PAGE_BYTES
                                      ? 1
                                      : -1];

static bool read_number_or_false(const uint8_t* at, int32_t* value) {
  uint32_t position = 0;
  while(position < NUMBER_BYTES && at[position] == ' ') position++;
  if(position == NUMBER_BYTES) return false;
  int32_t number = 0;
  for(; position < NUMBER_BYTES; position++) {
    if(at[position] < '0' || at[position] > '9') return false;
    number = number * 10 + (at[position] - '0');
  }
  *value = number;
  return true;
}

static bool read_slot_or_false(const uint8_t* at, int32_t* steps) {
  for(uint32_t column = 0; column < FT_MOTOR_POSITIONS_COLUMN_COUNT; column++) {
    const uint8_t* number_at = at + column * NUMBER_STRIDE;
    bool is_last = column + 1 == FT_MOTOR_POSITIONS_COLUMN_COUNT;
    if(is_last == false && number_at[NUMBER_BYTES] != ',') return false;
    if(read_number_or_false(number_at, &steps[column]) == false) return false;
  }
  return true;
}

bool ft_read_motor_positions_page(const uint8_t* page, size_t length_bytes,
                                  ft_motor_positions_page* read) {
  memset(read, 0, sizeof *read);
  if(length_bytes < FT_MOTOR_POSITIONS_PAGE_BYTES ||
     memcmp(page + SIGNATURE_AT, SIGNATURE, sizeof SIGNATURE) != 0) {
    return false;
  }
  memcpy(read->scanner_id, page + SCANNER_ID_AT, FT_SCANNER_ID_BYTES);
  for(uint32_t slot = 0; slot < FT_MOTOR_POSITIONS_SLOT_COUNT; slot++) {
    read->has_slot[slot] =
      read_slot_or_false(page + SLOTS_AT + slot * SLOT_STRIDE,
                         read->slot_ccd_optic_drum_steps[slot]);
  }
  return true;
}
