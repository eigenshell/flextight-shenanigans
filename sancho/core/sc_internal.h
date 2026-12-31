/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_INTERNAL_H
#define SC_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "io_scsi.h"
#include "sancho.h"

extern uint8_t sc_kept_inquiry[SC_KEPT_INQUIRY_LENGTH];
extern int32_t sc_kept_inquiry_length;
extern bool sc_has_sent_scan_descriptor_since_the_microcode_started;

#define SC_LONGEST_HOST_PATH_THE_DRIVER_MAY_NAME 4096
#define SC_WORDS_AROUND_A_PATH_BYTES 512
#define SC_NOT_INLINED_SO_ITS_BUFFERS_LEAVE_THE_STACK_WITH_IT \
  __attribute__((noinline))

#ifndef SC_SAY_TEXT_ON_THE_STACK_BYTES_LONGER_IS_CUT
#define SC_SAY_TEXT_ON_THE_STACK_BYTES_LONGER_IS_CUT \
  (SC_LONGEST_HOST_PATH_THE_DRIVER_MAY_NAME + SC_WORDS_AROUND_A_PATH_BYTES)
#endif

void sc_keep_scanner_id_read_once(
  const uint8_t flash_bytes[SC_SCANNER_ID_LENGTH]);

void sc_keep_scanner_id_if_both_reads_agree(
  const uint8_t first_read[SC_SCANNER_ID_LENGTH],
  const uint8_t second_read[SC_SCANNER_ID_LENGTH]);

void sc_say(const sc_message_target* message_or_null, sc_message_stream stream,
            const char* format, ...);

#endif
