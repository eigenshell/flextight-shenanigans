/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_RECORD_H
#define QX_CLI_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QX_CLI_RECORD_HEAD_BYTES 9
#define QX_CLI_RECORD_WORD_BYTES 64

typedef enum qx_cli_record_type {
  QX_CLI_RECORD_HEADER = 1,
  QX_CLI_RECORD_CAL = 2,
  QX_CLI_RECORD_FAUL = 3,
  QX_CLI_RECORD_IMAGE = 4,
  QX_CLI_RECORD_END = 5,
  QX_CLI_RECORD_ERROR = 6
} qx_cli_record_type;

typedef struct qx_cli_record {
  uint8_t type;
  uint32_t index;
  uint32_t length;
  const uint8_t* body;
} qx_cli_record;

void qx_cli_record_read_head(const uint8_t head[QX_CLI_RECORD_HEAD_BYTES],
                             qx_cli_record* record);

bool qx_cli_record_read_whole(const uint8_t* bytes, size_t length,
                              qx_cli_record* record);

bool qx_cli_record_ends_task_data(const qx_cli_record* record);

bool qx_cli_record_ends_crop(const qx_cli_record* record, uint32_t crop);

bool qx_cli_record_header_word(const char* text, size_t length, const char* key,
                               char value[QX_CLI_RECORD_WORD_BYTES]);

uint32_t qx_cli_record_header_number_or_0(const char* text, size_t length,
                                          const char* key);

#endif
