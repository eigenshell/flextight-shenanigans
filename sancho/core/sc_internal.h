/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_INTERNAL_H
#define SC_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "io_scsi.h"
#include "sancho.h"

extern uint8_t g_kept_inquiry[SC_KEPT_INQUIRY_LENGTH];
extern int32_t g_kept_inquiry_length;
extern bool g_has_sent_scan_descriptor_since_the_microcode_started;

/* the longest message sc_say passes on (with its NUL): room for a whole
 * host path (4096 bytes on Linux; ftio names one when a candidate does
 * not open) and the words around it. sc_say keeps it on the stack: a
 * build with a small stack (the Pico's) sets its own, longer text is
 * cut. */
#ifndef SC_MESSAGE_MAX
#define SC_MESSAGE_MAX (4096 + 512)
#endif

void sc_say(const sc_message_target* message_or_null, sc_message_stream stream,
            const char* format, ...);

#endif
