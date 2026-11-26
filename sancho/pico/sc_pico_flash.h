/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's data partition on the Pico 2 W's flash (plan S2): the fixed
 * region 0x3C0000..0x400000 at the top of the 4 MB chip, as an sc_flash
 * (sc_flash.h) for the portable code. Nothing below 0x3C0000 is ever
 * touched: every offset is checked against the region first.
 *
 * Erasing and programming take the chip out of execute-in-place (XIP)
 * mode, so no code may run from flash meanwhile. The firmware never
 * starts core 1 (it waits in the boot ROM), and each operation runs
 * with core 0's interrupts off (pico_flash's flash_safe_execute). */
#ifndef SC_PICO_FLASH_H
#define SC_PICO_FLASH_H

#include <stdint.h>

#include "sc_flash.h"

/* where the region starts, as an offset into the flash chip */
#define SC_PICO_DATA_PARTITION_OFFSET 0x3C0000u
/* its bytes (256 KiB) */
#define SC_PICO_DATA_PARTITION_BYTES 0x40000u
/* the chip it was laid out for (Pico 2 W: 4 MB) */
#define SC_PICO_FLASH_CHIP_BYTES 0x400000u

/* Fills flash with the data partition's functions, after reading the
 * chip's size from its JEDEC id.
 * Returns 0, or -1 when the chip is smaller than 4 MB (then the region
 * would land on the firmware): flash->size is 0 and every call fails. */
int32_t sc_pico_flash_open(sc_flash* flash);

#endif
