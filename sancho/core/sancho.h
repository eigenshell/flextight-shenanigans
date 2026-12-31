/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SANCHO_H
#define SANCHO_H
#include <stdbool.h>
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

scanner_info sc_find_and_open_scanner(
  sc_connect_mode mode, sc_inquiry_report* report_or_null,
  const sc_message_target* told_unopenable_candidates_or_null);

#define SC_KEPT_INQUIRY_LENGTH 96

int32_t sc_copy_kept_inquiry(uint8_t response_out[SC_KEPT_INQUIRY_LENGTH]);

#define SC_SCANNER_ID_LENGTH 10

bool sc_copy_kept_scanner_id(char scanner_id_out[SC_SCANNER_ID_LENGTH + 1]);

bool sc_copy_scanner_id_read_twice(
  char scanner_id_or_empty_out[SC_SCANNER_ID_LENGTH + 1]);

bool sc_is_another_scanner_connected(
  const char* owner_id_or_empty,
  char connected_id_out[SC_SCANNER_ID_LENGTH + 1]);

#define SC_OF_ANOTHER_SCANNER_FORMAT \
  "%s: not used: it belongs to scanner %s, not to %s"

void sc_close_scanner(scanner_info* info);

#endif
