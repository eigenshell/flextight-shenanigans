/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SDK_FAKE_PICO_UNIQUE_ID_H
#define SDK_FAKE_PICO_UNIQUE_ID_H

#include <stdint.h>

#define PICO_UNIQUE_BOARD_ID_SIZE_BYTES 8

typedef struct pico_unique_board_id_t {
  uint8_t id[PICO_UNIQUE_BOARD_ID_SIZE_BYTES];
} pico_unique_board_id_t;

void pico_get_unique_board_id(pico_unique_board_id_t* id_out);

#endif
