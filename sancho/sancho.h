/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SANCHO_H
#define SANCHO_H
#include <stdint.h>

#include "../ftio/ftio.h"

typedef struct scanner_info {
  /* the scanner's handle; NO_SCANNER = none found */
  io_scanner_handle device_handle;
  /* the scanner's answer to "who are you?" (imacon / loader) */
  uint8_t inquiry_response[96];
  /* how many bytes of inquiry_response the scanner sent */
  uint32_t inquiry_length;
  /* 1 = bootloader running (needs firmware), 0 = firmware running */
  uint32_t is_loader;
} scanner_info;

/* Which answers sc_find_and_open_scanner may keep. */
typedef enum {
  /* the microcode, or else the first loader: the loader and the
   * microcode can answer on different candidates (seen: Scanner0 loader,
   * Scanner4 microcode), so a loader is kept only while no later
   * candidate answers with the microcode */
  SC_PREFER_MICROCODE,
  /* the microcode only, never a loader (after an upload) */
  SC_MICROCODE_ONLY
} sc_connect_mode;

/* Told about every candidate's INQUIRY answer while probing.
 * candidate_index  the candidate's number (scanner_candidate_path gives
 *                  its path)
 * inquiry_response the answer; NULL when the candidate never answered
 * inquiry_length   bytes in the answer; -1 when it never answered */
typedef void sc_inquiry_report(uint32_t candidate_index,
                               const uint8_t* inquiry_response,
                               int32_t inquiry_length);

/* Where a message would have gone when ftpoc printed it itself. */
typedef enum {
  /* ordinary progress (ftpoc: stdout) */
  SC_MESSAGE_OUT,
  /* a problem the user must see (ftpoc: stderr) */
  SC_MESSAGE_ERROR
} sc_message_stream;

/* Receives one message (one or more whole lines, each ending in a
 * newline). Sancho never prints; the caller decides what to do with it. */
typedef void sc_message_function(sc_message_stream stream, const char* text);

/* Opens every candidate in turn and asks it INQUIRY (up to 8 times: a
 * fresh handle can fail its first few). Keeps the one that answers as
 * Imacon, following mode. On success g_scanner is the kept handle and
 * g_inq / g_inq_n (sc_internal.h) hold its answer.
 * report    called for each answer and each silent candidate; NULL: none
 * Returns the kept scanner, or device_handle NO_SCANNER when none
 * answered (g_scanner is then NO_SCANNER, g_inq untouched). */
scanner_info sc_find_and_open_scanner(sc_connect_mode mode,
                                      sc_inquiry_report* report);

/* Closes the scanner (nothing when none is open) and resets its handle. */
void sc_close_scanner(scanner_info* info);

#endif
