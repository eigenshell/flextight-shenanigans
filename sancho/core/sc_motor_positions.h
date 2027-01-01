/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MOTOR_POSITIONS_H
#define SC_MOTOR_POSITIONS_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_motor_positions_page.h"

void sc_note_first_read_of_motor_positions(const uint8_t* page,
                                           uint32_t length_bytes);

void sc_offer_motor_positions_if_both_reads_agree(const uint8_t* second_read,
                                                  uint32_t length_bytes,
                                                  const char* scanner_id);

bool sc_take_offered_motor_positions(ft_motor_positions_page* taken);

#endif
