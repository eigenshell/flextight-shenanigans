/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FIRMWARE_H
#define SC_FIRMWARE_H

#include <stddef.h>
#include <stdint.h>

#include "sancho.h"

/* The microcode upload: after a power-up the scanner runs its boot
 * loader ("SCSI Loader") and needs MICROCOD.3XX before anything else. */

/* Finds the MICROCOD.3XX to upload (libft ft_find_microcode_paths: the
 * --microcode path in g_microcode, else beside the program, then the
 * current directory) and copies its path into path (cap bytes).
 * message   receives the paths tried when none exists; NULL: silent
 * Returns 0, or -1 when no candidate file exists. */
int32_t sc_find_microcode(char* path, size_t cap, sc_message_function* message);

/* Uploads file_name to the loader: 16 chunks of a 10-byte header + 4096 code
 * bytes, then the 10-byte run trailer, then polls until idle and waits
 * (up to 30 s) for the microcode to answer INQUIRY, probing again with
 * SC_MICROCODE_ONLY when it moves to another candidate.
 * Refused unless INQUIRY names the loader, as FlexColor only uploads
 * then: the resident microcode parses the same packets as maintenance
 * commands.
 * message   receives every step (as ftpoc prints it); NULL: silent
 * report    passed on to sc_find_and_open_scanner while probing
 * Returns 0 with g_scanner on the microcode's handle, or -1. */
int32_t sc_upload_microcode(const char* file_name, sc_message_function* message,
                            sc_inquiry_report* report);

#endif
