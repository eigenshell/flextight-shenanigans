/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_motor_positions.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static ft_motor_positions_page g_first_read;
static ft_motor_positions_page g_second_read_then_offered;
static bool g_is_offer_waiting;

static bool are_the_same(const ft_motor_positions_page* first,
                         const ft_motor_positions_page* second) {
  return strcmp(first->scanner_id, second->scanner_id) == 0 &&
         memcmp(first->has_slot, second->has_slot, sizeof first->has_slot) ==
           0 &&
         memcmp(first->slot_ccd_optic_drum_steps,
                second->slot_ccd_optic_drum_steps,
                sizeof first->slot_ccd_optic_drum_steps) == 0;
}

void sc_note_first_read_of_motor_positions(const uint8_t* page,
                                           uint32_t length_bytes) {
  ft_read_motor_positions_page(page, length_bytes, &g_first_read);
}

void sc_offer_motor_positions_if_both_reads_agree(const uint8_t* second_read,
                                                  uint32_t length_bytes,
                                                  const char* scanner_id) {
  if(__atomic_load_n(&g_is_offer_waiting, __ATOMIC_ACQUIRE)) return;
  ft_motor_positions_page* second = &g_second_read_then_offered;
  if(ft_read_motor_positions_page(second_read, length_bytes, second) &&
     strcmp(second->scanner_id, scanner_id) == 0 &&
     are_the_same(&g_first_read, second)) {
    __atomic_store_n(&g_is_offer_waiting, true, __ATOMIC_RELEASE);
  }
}

bool sc_take_offered_motor_positions(ft_motor_positions_page* taken) {
  if(__atomic_load_n(&g_is_offer_waiting, __ATOMIC_ACQUIRE) == false) {
    return false;
  }
  *taken = g_second_read_then_offered;
  __atomic_store_n(&g_is_offer_waiting, false, __ATOMIC_RELEASE);
  return true;
}
