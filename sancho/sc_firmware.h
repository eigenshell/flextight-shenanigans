/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FIRMWARE_H
#define SC_FIRMWARE_H

#include <stddef.h>
#include <stdint.h>

#include "sancho.h"

/* The microcode upload: after a power-up the scanner runs its boot
 * loader ("SCSI Loader") and needs MICROCOD.3XX before anything else. */

/* How sc_upload_microcode ended. The plain results keep the numbers the
 * old int result had (0 worked, -1 failed). */
typedef enum {
  /* uploaded: g_io_scanner is the microcode's handle */
  SC_UPLOAD_DONE = 0,
  /* not uploaded or failed on the way (the messages said why) */
  SC_UPLOAD_FAILED = -1,
  /* the scanner is the loader, but image is NULL or not
   * FT_UPLOAD_CHUNK_COUNT x FT_UPLOAD_CHUNK_BYTES (65536) bytes: nothing
   * was sent after the INQUIRY and nothing was said (the caller knows
   * why the image is wrong) */
  SC_UPLOAD_BAD_IMAGE = -2,
  /* uploaded and committed, but the microcode never answered INQUIRY
   * within 30 s (only the loader, or nothing): nothing was said about
   * that, the caller words it (power-cycle and retry) */
  SC_UPLOAD_NO_ANSWER = -3
} sc_upload_result;

/* Uploads the microcode image to the loader. First INQUIRY: refused
 * unless it names the loader, as FlexColor only uploads then (the
 * resident microcode parses the same packets as maintenance commands).
 * Only then is image checked; then the loader's D800 page, 16 chunks of
 * a 10-byte header + 4096 code bytes, the 10-byte run trailer, polls
 * until idle, and waits (up to 30 s) for the microcode to answer
 * INQUIRY, probing again with SC_MICROCODE_ONLY when it moves to another
 * candidate.
 * image     the whole MICROCOD.3XX in memory (NULL: could not be read)
 * length    bytes in image (65536 for a good file)
 * message   receives every step (as ft prints it); NULL: silent
 * report    passed on to sc_find_and_open_scanner while probing (with
 *           message)
 * Returns SC_UPLOAD_DONE with g_io_scanner on the microcode's handle, or
 * one of the failures above. */
sc_upload_result sc_upload_microcode(const uint8_t* image, size_t length,
                                     sc_message_function* message,
                                     sc_inquiry_report* report);

#endif
