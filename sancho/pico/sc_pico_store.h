/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The server firmware's own records (the Pico port, Part E): what
 * ftwebd keeps as files in its run folder, here power-safe A/B records
 * (sc_record.h) in the store region (sc_pico_flash.h), each at a fixed
 * place:
 *
 *   0x00000  focusmap   2 x 40 KiB  the focus map's text (sc_focusmap)
 *   0x14000  focus.txt  2 x 8 KiB   the lens model (PUT /api/focus.txt)
 *   0x18000  dmax.txt   2 x 8 KiB   the page's Dmax table
 *   0x1C000  tls        2 x 4 KiB   the HTTPS key and certificate
 *
 * A record is read in place (the flash is mapped): what sc_pico_store_find
 * gives stays good until that record's next write but one (a write goes
 * to the other copy). Writes erase and program with core 1 paused
 * (sc_pico_flash.c): call them from core 0's loop, never from the
 * executor. */
#ifndef SC_PICO_STORE_H
#define SC_PICO_STORE_H

#include <stddef.h>
#include <stdint.h>

/* Opens the store region. 0, or -1 (a chip under 4 MB: every record is
 * missing and every write fails). */
int32_t sc_pico_store_open(void);

/* name's newest record, in place: its bytes and *length; NULL when
 * there is none (never written, both copies broken, an unknown name). */
const uint8_t* sc_pico_store_find(const char* name, uint32_t* length);

/* name's record written whole (a reader has the old or the new; a
 * failed write leaves the old). 0, or -1 (an unknown name, too long for
 * its place, the flash failed). */
int32_t sc_pico_store_write(const char* name, const uint8_t* bytes,
                            size_t length);

/* the most a record of name holds (0: an unknown name) */
uint32_t sc_pico_store_capacity(const char* name);

#endif
