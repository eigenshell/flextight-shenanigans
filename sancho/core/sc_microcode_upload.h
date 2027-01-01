/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MICROCODE_UPLOAD_H
#define SC_MICROCODE_UPLOAD_H

#include <stddef.h>
#include <stdint.h>

#include "ft_upload.h"
#include "sancho.h"

#define SC_UPLOAD_CHUNK_HEADER_BYTES 10
#define SC_UPLOAD_PACKET_BYTES \
  (FT_UPLOAD_CHUNK_BYTES + SC_UPLOAD_CHUNK_HEADER_BYTES)

typedef enum {
  SC_UPLOAD_DONE = 0,
  SC_UPLOAD_FAILED = -1,
  SC_UPLOAD_BAD_IMAGE_NOTHING_SENT = -2,
  SC_UPLOAD_NO_MICROCODE_ANSWER = -3
} sc_upload_result;

typedef enum {
  SC_RESTART_LOADER_ANSWERS,
  SC_RESTART_REFUSED_AND_NOTHING_CHANGED,
  SC_RESTART_MICROCODE_KEPT_RUNNING,
  SC_RESTART_NO_ANSWER
} sc_restart_result;

sc_restart_result sc_restart_into_the_loader(
  io_scanner_handle scanner, const sc_message_target* message_or_null);

sc_upload_result sc_upload_microcode(io_scanner_handle* scanner_reopened,
                                     const uint8_t* image_or_null,
                                     size_t length,
                                     uint8_t packet[SC_UPLOAD_PACKET_BYTES],
                                     const sc_message_target* message_or_null,
                                     sc_inquiry_report* report);

#endif
