/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SANCHO_H
#define SANCHO_H
#include <stdint.h>

#include "io_scsi.h"

typedef struct scanner_info {
  io_scanner_handle device_handle;
  uint8_t inquiry_response[96];
  uint32_t inquiry_length;
  uint32_t is_loader;
} scanner_info;

typedef enum { SC_PREFER_MICROCODE, SC_MICROCODE_ONLY } sc_connect_mode;

typedef void sc_inquiry_report(uint32_t candidate_index,
                               const uint8_t* inquiry_response_or_null,
                               int32_t inquiry_length_or_minus_1);

typedef enum { SC_MESSAGE_OUT, SC_MESSAGE_ERROR } sc_message_stream;

typedef void sc_message_function(void* context, sc_message_stream stream,
                                 const char* whole_lines_text);

typedef struct sc_message_target {
  sc_message_function* function;
  void* context;
} sc_message_target;

/* Opens every candidate in turn and asks it INQUIRY (up to 8 times: a
 * fresh handle can fail its first few). Keeps the one that answers as
 * Imacon, following mode. On success g_io_open_scanner_or_none is the
 * kept handle and its answer is kept (sc_copy_kept_inquiry gives it).
 * report    called for each answer and each silent candidate; NULL: none
 * message   told (SC_MESSAGE_ERROR) about a candidate that could not be
 *           opened for a reason the user must see (busy, forbidden);
 *           NULL: silent
 * Returns the kept scanner, or device_handle IO_NO_SCANNER when none
 * answered (g_io_open_scanner_or_none is then IO_NO_SCANNER, the kept
 * answer untouched). */
scanner_info sc_find_and_open_scanner(sc_connect_mode mode,
                                      sc_inquiry_report* report,
                                      const sc_message_target* message);

#define SC_KEPT_INQUIRY_LENGTH 96

int32_t sc_copy_kept_inquiry(uint8_t response_out[SC_KEPT_INQUIRY_LENGTH]);

void sc_close_scanner(scanner_info* info);

#endif
