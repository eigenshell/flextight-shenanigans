/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's data partition on the Pico 2 W's flash (plan S2): the fixed
 * region 0x3C0000..0x400000 at the top of the 4 MB chip, as an sc_flash
 * (sc_flash.h) for the portable code. Nothing below 0x3C0000 is ever
 * touched: every offset is checked against the region first.
 *
 * Erasing and programming take the chip out of execute-in-place (XIP)
 * mode, so no code may run from flash meanwhile: each operation runs
 * with this core's interrupts off and, in the server firmware once its
 * executor runs, core 1 paused in RAM (sc_pico_flash_safely). */
#ifndef SC_PICO_FLASH_H
#define SC_PICO_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

/* where the region starts, as an offset into the flash chip */
#define SC_PICO_DATA_PARTITION_OFFSET 0x3C0000u
/* its bytes (256 KiB) */
#define SC_PICO_DATA_PARTITION_BYTES 0x40000u
/* The server firmware's store (the Pico port, Part E): Sancho's own
 * records, 0x3A0000..0x3C0000, right below the data partition and
 * above the two 1.75 MB update slots the update spec plans (A from
 * 0x2000, B up to 0x382000). The image itself must stay below it
 * (CMakeLists.txt checks). */
#define SC_PICO_STORE_PARTITION_OFFSET 0x3A0000u
#define SC_PICO_STORE_PARTITION_BYTES 0x20000u
/* the chip it was laid out for (Pico 2 W: 4 MB) */
#define SC_PICO_FLASH_CHIP_BYTES 0x400000u

/* Fills flash with the data partition's functions, after reading the
 * chip's size from its JEDEC id.
 * Returns 0, or -1 when the chip is smaller than 4 MB (then the region
 * would land on the firmware): flash->size is 0 and every call fails. */
int32_t sc_pico_flash_open(sc_flash* flash);

/* function(param) with no code read from flash meanwhile: interrupts
 * off on this core, and core 1, once it runs, paused in RAM. Every
 * erase, program and flash command goes through it. PICO_OK, or the
 * SDK's error (core 1 did not pause in time). */
int sc_pico_flash_safely(void (*function)(void*), void* param);

/* Core 1 runs and has called flash_safe_execute_core_init: flash work
 * pauses it from now on (sc_thread_pico.c, once). */
void sc_pico_flash_note_core1(void);

/* true once sc_pico_flash_note_core1 was called */
bool sc_pico_flash_is_core1_running(void);

/* The same for the store. */
int32_t sc_pico_flash_open_store(sc_flash* flash);

/* Where the region's byte at offset is mapped (XIP: read it in place;
 * a write to the region changes what is there). */
const uint8_t* sc_pico_flash_mapped(const sc_flash* flash, uint32_t offset);

#endif
