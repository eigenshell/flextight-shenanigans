/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SANCHO_H
#define SANCHO_H
#include <stdint.h>

#include "../ftio/io_scsi.h"

typedef struct scanner_info {
  /* the scanner's handle; IO_NO_SCANNER = none found */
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
 * candidate_index  the candidate's number (on a host, io_host.h's
 *                  io_candidate_path gives its path)
 * inquiry_response the answer; NULL when the candidate never answered
 * inquiry_length   bytes in the answer; -1 when it never answered */
typedef void sc_inquiry_report(uint32_t candidate_index,
                               const uint8_t* inquiry_response,
                               int32_t inquiry_length);

/* Where a message would have gone when ft printed it itself. */
typedef enum {
  /* ordinary progress (ft: stdout) */
  SC_MESSAGE_OUT,
  /* a problem the user must see (ft: stderr) */
  SC_MESSAGE_ERROR
} sc_message_stream;

/* Receives one message (one or more whole lines, each ending in a
 * newline). Sancho never prints; the caller decides what to do with it. */
typedef void sc_message_function(sc_message_stream stream, const char* text);

/* Opens every candidate in turn and asks it INQUIRY (up to 8 times: a
 * fresh handle can fail its first few). Keeps the one that answers as
 * Imacon, following mode. On success g_io_scanner is the kept handle
 * and its answer is kept (sc_get_kept_inquiry gives it).
 * report    called for each answer and each silent candidate; NULL: none
 * message   told (SC_MESSAGE_ERROR) about a candidate that could not be
 *           opened for a reason the user must see (busy, forbidden);
 *           NULL: silent
 * Returns the kept scanner, or device_handle IO_NO_SCANNER when none
 * answered (g_io_scanner is then IO_NO_SCANNER, the kept answer
 * untouched). */
scanner_info sc_find_and_open_scanner(sc_connect_mode mode,
                                      sc_inquiry_report* report,
                                      sc_message_function* message);

/* bytes in the kept INQUIRY answer */
#define SC_KEPT_INQUIRY_LENGTH 96

/* Copies the kept INQUIRY answer into response: the open scanner's, from
 * sc_find_and_open_scanner, or the microcode's after sc_upload_microcode.
 * Asks the scanner nothing.
 * Returns how many bytes of it the scanner sent; 0 when there is none
 * yet. */
int32_t sc_get_kept_inquiry(uint8_t response[SC_KEPT_INQUIRY_LENGTH]);

/* Closes the scanner (nothing when none is open) and resets its handle. */
void sc_close_scanner(scanner_info* info);

#endif
