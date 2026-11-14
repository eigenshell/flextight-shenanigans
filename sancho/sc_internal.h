/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_INTERNAL_H
#define SC_INTERNAL_H

/* Sancho's shared state, one owner file each. Private to sancho/ and to
 * ft/main.c while it still reaches into it; these globals become a handle
 * later. */

#include <stdint.h>

#include "../ftio/ftio.h"
#include "sancho.h"

/* sc_connect.c: the kept device's INQUIRY answer (g_inq_n bytes; 0: none
 * yet) */
extern uint8_t g_inq[96];
extern int32_t g_inq_n;

/* sc_commands.c: the basic CDBs */
extern const uint8_t CDB_INQUIRY[6];
extern const uint8_t CDB_POLL[6];
extern const uint8_t CDB_WIN[10];
extern const uint8_t CDB_GRAB[10];
extern const uint8_t CDB_PAGE[10];
extern const uint8_t CDB_SCANSTOP[6];

/* sc_firmware.c: --microcode PATH (NULL: beside the program, then the
 * current directory) */
extern const char* g_microcode;

/* sc_message.c: formats a message (printf style) and hands it to message;
 * nothing when message is NULL */
void sc_say(sc_message_function* message, sc_message_stream stream,
            const char* format, ...);

/* sc_motion.c: the moves' descriptor templates */
extern const uint8_t IDLE_WIN[84];
extern const uint8_t EXIT_WIN[84];
/* sc_motion.c: the resolution field (ppi x 10000) as far as this process
 * has commanded it; seeded by sc_park, updated by the moves. Display
 * only. */
extern int64_t g_pos;
/* 1 once g_pos is known */
extern int32_t g_pos_known;

#endif
