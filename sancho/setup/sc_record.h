/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_RECORD_H
#define SC_RECORD_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

#define SC_RECORD_HEADER_BYTES 20
#define SC_RECORD_FORMAT 1
#define SC_RECORD_PAGE_MAX 256

typedef struct sc_record {
  const sc_flash* flash;
  uint32_t offset;
  uint32_t copy_bytes;
} sc_record;

typedef struct sc_record_writer {
  sc_record record;
  uint32_t copy_index;
  uint32_t copy_start;
  uint32_t sequence;
  uint32_t payload_bytes;
  uint32_t erased_bytes;
  uint32_t sent_payload_crc;
  bool is_open;
  bool has_failed;
  uint8_t header_page[SC_RECORD_PAGE_MAX];
  uint8_t filling_page[SC_RECORD_PAGE_MAX];
} sc_record_writer;

typedef enum sc_record_found {
  SC_RECORD_FOUND,
  SC_RECORD_EMPTY,
  SC_RECORD_FAILED
} sc_record_found;

bool sc_record_fits(const sc_record* record);

uint32_t sc_record_capacity(const sc_record* record);

sc_record_found sc_record_read(const sc_record* record, uint8_t* payload,
                               uint32_t payload_capacity_bytes,
                               uint32_t* payload_bytes);

sc_record_found sc_record_locate(const sc_record* record,
                                 uint32_t* payload_offset_in_region_or_0,
                                 uint32_t* payload_bytes_or_0);

int32_t sc_record_write(const sc_record* record, const uint8_t* payload,
                        uint32_t payload_bytes);

int32_t sc_record_write_in_two(const sc_record* record, const uint8_t* first,
                               uint32_t first_bytes, const uint8_t* then,
                               uint32_t then_bytes);

int32_t sc_record_write_start(sc_record_writer* writer,
                              const sc_record* record);

int32_t sc_record_write_add(sc_record_writer* writer, const uint8_t* bytes,
                            uint32_t length);

int32_t sc_record_write_finish(sc_record_writer* writer);

void sc_record_write_abort(sc_record_writer* writer);

int32_t sc_record_wipe(const sc_record* record);

int32_t sc_record_wipe_if_stored(const sc_record* record);

uint32_t sc_record_crc32(uint32_t crc_so_far, const uint8_t* data,
                         uint32_t length);

#endif
