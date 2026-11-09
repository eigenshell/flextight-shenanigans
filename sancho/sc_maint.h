/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MAINT_H
#define SC_MAINT_H

#include <stdint.h>

#include "../libft/ft_maint.h"
#include "sancho.h"

/* Maintenance: one whitelisted microcode maintenance packet or memory
 * read (libft ft_maint.h builds them), only while the scanner is idle,
 * and the flash backup. Writes complete on the bus before the scanner
 * acts on them, so "sent" proves nothing: check with a peek. */

/* bus silence after a maintenance write */
#define SC_MAINT_SETTLE_MS 3000
/* the flash dump: E000:0000..F000:FFFF (128 KiB), then the loader
 * C000:0000..7FFF */
#define SC_FLASH_DUMP_BYTES (2 * 0x10000 + FT_MAINT_LOADER_BYTES)

/* Polls until idle (0000), reporting every status. Poll 0800 = flag 7639
 * "3b/24 command pending" (the reply is 08 00 while it is set), not a
 * motor state. 0, or -1 after 10 s (said why). */
int32_t sc_maint_wait_idle(sc_message_function* message);

/* One poll: 0 when the scanner is idle right now, else -1 (refusing,
 * said why). */
int32_t sc_maint_check_idle(sc_message_function* message);

/* Reads the non-volatile memory into image (SC_FLASH_DUMP_BYTES) in 1 KiB
 * READ BUFFER pieces; the first is byte for byte FlexColor's "buffer
 * e0/400" read. Reads only. Checks idle first. Returns the bytes read
 * (SC_FLASH_DUMP_BYTES), or -1 (said why; after a failed read it waits
 * for idle). */
int32_t sc_maint_read_flash(uint8_t* image, sc_message_function* message);

/* A memory read (peek) with an ft_build_memory_read command into buffer
 * (zeroed first). The bytes read, or a negative transport code. */
int32_t sc_maint_peek(const uint8_t command[10], uint8_t* buffer,
                      uint32_t length);

/* Sends one maintenance packet (ft_build_port_write /
 * ft_build_memory_write). The bytes sent, or a negative transport code. */
int32_t sc_maint_send(const uint8_t command[10], uint8_t* packet,
                      uint32_t length);

/* After a sent write: the completed 3b sets "pending" (7639, poll 0800)
 * and the main loop runs it only while the last CDB opcode (8f42) is
 * still 3b: any command sent before that (a poll) overwrites 8f42, the
 * packet is never run and 7639 stays set until the next scan. So stay
 * off the bus for SC_MAINT_SETTLE_MS first, then wait for idle. 0, or
 * -1 (still pending: the write was probably NOT executed). */
int32_t sc_maint_await_write(sc_message_function* message);

#endif
