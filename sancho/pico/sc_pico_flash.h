/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_FLASH_H
#define SC_PICO_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

#define SC_PICO_DATA_PARTITION_OFFSET 0x3C0000u
#define SC_PICO_DATA_PARTITION_BYTES 0x40000u
#define SC_PICO_STORE_PARTITION_OFFSET 0x3A0000u
#define SC_PICO_STORE_PARTITION_BYTES 0x20000u
#define SC_PICO_FLASH_CHIP_BYTES 0x400000u
_Static_assert(SC_PICO_STORE_PARTITION_OFFSET + SC_PICO_STORE_PARTITION_BYTES ==
                 SC_PICO_DATA_PARTITION_OFFSET,
               "the store ends where the data partition starts");
_Static_assert(SC_PICO_DATA_PARTITION_OFFSET + SC_PICO_DATA_PARTITION_BYTES ==
                 SC_PICO_FLASH_CHIP_BYTES,
               "the data partition ends at the chip's end");

int32_t sc_pico_flash_open_data_partition(sc_flash* flash);

int sc_pico_flash_run_with_no_flash_reads(void (*function)(void*),
                                          void* argument);

void sc_pico_flash_note_core1_pausable(void);

bool sc_pico_flash_is_core1_running(void);

int32_t sc_pico_flash_open_store(sc_flash* flash);

const uint8_t* sc_pico_flash_mapped_address(const sc_flash* flash,
                                            uint32_t offset);

#endif
