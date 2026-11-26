/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_INTERNAL_H
#define SC_INTERNAL_H

/* Sancho's shared state, one owner file each. Private to sancho/: only
 * sancho's own sc_*.c include it (callers use the public sc_*.h); these
 * globals become a handle later. */

#include <stdint.h>

#include "../ftio/io_scsi.h"
#include "sancho.h"

/* sc_connect.c: the kept device's INQUIRY answer (g_inq_n bytes; 0: none
 * yet); outside sancho: sc_get_kept_inquiry */
extern uint8_t g_inq[SC_KEPT_INQUIRY_LENGTH];
extern int32_t g_inq_n;

/* the longest message sc_say passes on (with its NUL): room for a whole
 * host path (4096 bytes on Linux; ftio names one when a candidate does
 * not open) and the words around it. sc_say keeps it on the stack: a
 * build with a small stack (the Pico's) sets its own, longer text is
 * cut. */
#ifndef SC_MESSAGE_MAX
#define SC_MESSAGE_MAX (4096 + 512)
#endif

/* sc_message.c: formats a message (printf style) and hands it to message;
 * nothing when message is NULL */
void sc_say(sc_message_function* message, sc_message_stream stream,
            const char* format, ...);

#endif
