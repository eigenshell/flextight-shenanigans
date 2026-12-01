/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_record.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define CRC_CHUNK_BYTES 64
#define MAGIC_AT 0
#define FORMAT_AT 4
#define RESERVED_AT 6
#define SEQUENCE_AT 8
#define LENGTH_AT 12
#define CRC_AT 16
#define CRC32_POLYNOMIAL_REFLECTED 0xEDB88320u
#define ERASED_BYTE 0xFF
#define COPY_COUNT 2
#define HALF_SEQUENCE_RANGE 0x80000000u

static const uint8_t record_magic[4] = {'S', 'C', 'R', 'D'};

typedef struct copy_header {
  uint32_t sequence;
  uint32_t payload_bytes;
  uint32_t stored_crc;
} copy_header;

typedef enum copy_check {
  COPY_VALID,
  COPY_INVALID,
  COPY_UNREADABLE
} copy_check;

static void put_little_endian16(uint8_t* at, uint16_t value) {
  at[0] = (uint8_t)(value & 0xFF);
  at[1] = (uint8_t)(value >> 8);
}

static void put_little_endian32(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value & 0xFF);
  at[1] = (uint8_t)((value >> 8) & 0xFF);
  at[2] = (uint8_t)((value >> 16) & 0xFF);
  at[3] = (uint8_t)(value >> 24);
}

static uint16_t get_little_endian16(const uint8_t* at) {
  return (uint16_t)(at[0] | (at[1] << 8));
}

static uint32_t get_little_endian32(const uint8_t* at) {
  return (uint32_t)at[0] |
         ((uint32_t)at[1] << 8) |
         ((uint32_t)at[2] << 16) |
         ((uint32_t)at[3] << 24);
}

static uint32_t shift_reflected_crc_one_bit(uint32_t crc) {
  bool is_falling_bit_set = (crc & 1u) == 1u;
  crc = crc >> 1;
  if(is_falling_bit_set) crc = crc ^ CRC32_POLYNOMIAL_REFLECTED;
  return crc;
}

uint32_t sc_record_crc32(uint32_t crc_so_far, const uint8_t* data,
                         uint32_t length) {
  uint32_t inverted_register = ~crc_so_far;
  for(uint32_t i = 0; i < length; i++) {
    inverted_register = inverted_register ^ data[i];
    for(uint32_t bit = 0; bit < 8; bit++) {
      inverted_register = shift_reflected_crc_one_bit(inverted_register);
    }
  }
  return ~inverted_register;
}

bool sc_record_fits(const sc_record* record) {
  if(record == NULL || record->flash == NULL) return false;
  const sc_flash* flash = record->flash;
  if(flash->read == NULL || flash->erase == NULL || flash->program == NULL)
    return false;
  if(flash->sector_bytes == 0 || flash->page_bytes == 0) return false;
  if(flash->page_bytes > SC_RECORD_PAGE_MAX) return false;
  if(flash->sector_bytes % flash->page_bytes != 0) return false;
  if(record->copy_bytes <= SC_RECORD_HEADER_BYTES) return false;
  if(record->copy_bytes % flash->sector_bytes != 0) return false;
  if(record->offset % flash->sector_bytes != 0) return false;
  if(record->offset > flash->sector_multiple_region_bytes) return false;
  uint32_t bytes_after_offset =
    flash->sector_multiple_region_bytes - record->offset;
  if(bytes_after_offset / COPY_COUNT < record->copy_bytes) return false;
  return true;
}

uint32_t sc_record_capacity(const sc_record* record) {
  if(sc_record_fits(record) == false) return 0;
  return record->copy_bytes - SC_RECORD_HEADER_BYTES;
}

static uint32_t get_copy_start(const sc_record* record, uint32_t copy_index) {
  return record->offset + copy_index * record->copy_bytes;
}

static bool is_sequence_newer_across_wrap(uint32_t sequence,
                                          uint32_t than_sequence) {
  uint32_t steps_ahead = sequence - than_sequence;
  return steps_ahead != 0 && steps_ahead < HALF_SEQUENCE_RANGE;
}

static copy_check check_copy(const sc_record* record, uint32_t copy_index,
                             copy_header* header) {
  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, copy_index);
  uint8_t head[SC_RECORD_HEADER_BYTES];
  if(flash->read(flash->ctx, start, head, sizeof head) != 0)
    return COPY_UNREADABLE;
  if(memcmp(head + MAGIC_AT, record_magic, sizeof record_magic) != 0)
    return COPY_INVALID;
  if(get_little_endian16(head + FORMAT_AT) != SC_RECORD_FORMAT)
    return COPY_INVALID;
  header->sequence = get_little_endian32(head + SEQUENCE_AT);
  header->payload_bytes = get_little_endian32(head + LENGTH_AT);
  header->stored_crc = get_little_endian32(head + CRC_AT);
  if(header->payload_bytes > record->copy_bytes - SC_RECORD_HEADER_BYTES)
    return COPY_INVALID;
  uint32_t crc = sc_record_crc32(0, head, CRC_AT);
  uint8_t chunk[CRC_CHUNK_BYTES];
  uint32_t done = 0;
  while(done < header->payload_bytes) {
    uint32_t piece = header->payload_bytes - done;
    if(piece > sizeof chunk) piece = sizeof chunk;
    uint32_t at = start + SC_RECORD_HEADER_BYTES + done;
    if(flash->read(flash->ctx, at, chunk, piece) != 0) return COPY_UNREADABLE;
    crc = sc_record_crc32(crc, chunk, piece);
    done += piece;
  }
  if(crc != header->stored_crc) return COPY_INVALID;
  return COPY_VALID;
}

static sc_record_found find_newest(const sc_record* record,
                                   uint32_t* newest_copy_index,
                                   copy_header* header) {
  copy_header headers[COPY_COUNT];
  bool is_valid[COPY_COUNT];
  for(uint32_t copy = 0; copy < COPY_COUNT; copy++) {
    switch(check_copy(record, copy, &headers[copy])) {
      case COPY_VALID:
        is_valid[copy] = true;
        break;
      case COPY_INVALID:
        is_valid[copy] = false;
        break;
      case COPY_UNREADABLE:
        return SC_RECORD_FAILED;
    }
  }
  if(is_valid[0] == false && is_valid[1] == false) return SC_RECORD_EMPTY;
  uint32_t pick = 0;
  if(is_valid[0] == false) pick = 1;
  if(is_valid[0] &&
     is_valid[1] &&
     is_sequence_newer_across_wrap(headers[1].sequence, headers[0].sequence))
    pick = 1;
  *newest_copy_index = pick;
  *header = headers[pick];
  return SC_RECORD_FOUND;
}

sc_record_found sc_record_locate(const sc_record* record,
                                 uint32_t* payload_offset_in_region_or_0,
                                 uint32_t* payload_bytes_or_0) {
  *payload_offset_in_region_or_0 = 0;
  *payload_bytes_or_0 = 0;
  if(sc_record_fits(record) == false) return SC_RECORD_FAILED;
  uint32_t newest = 0;
  copy_header header;
  sc_record_found found = find_newest(record, &newest, &header);
  if(found != SC_RECORD_FOUND) return found;
  *payload_offset_in_region_or_0 =
    get_copy_start(record, newest) + SC_RECORD_HEADER_BYTES;
  *payload_bytes_or_0 = header.payload_bytes;
  return SC_RECORD_FOUND;
}

sc_record_found sc_record_read(const sc_record* record, uint8_t* payload,
                               uint32_t payload_capacity_bytes,
                               uint32_t* payload_bytes) {
  *payload_bytes = 0;
  if(sc_record_fits(record) == false) return SC_RECORD_FAILED;
  uint32_t newest = 0;
  copy_header header;
  sc_record_found found = find_newest(record, &newest, &header);
  if(found != SC_RECORD_FOUND) return found;
  if(header.payload_bytes > payload_capacity_bytes) return SC_RECORD_FAILED;
  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, newest);
  uint8_t head[SC_RECORD_HEADER_BYTES];
  if(flash->read(flash->ctx, start, head, sizeof head) != 0)
    return SC_RECORD_FAILED;
  if(header.payload_bytes > 0 &&
     flash->read(flash->ctx, start + SC_RECORD_HEADER_BYTES, payload,
                 header.payload_bytes) != 0)
    return SC_RECORD_FAILED;
  /* the copy was checked a moment ago; check again what actually
   * landed in payload, so a read glitch is never handed on */
  uint32_t crc = sc_record_crc32(0, head, CRC_AT);
  crc = sc_record_crc32(crc, payload, header.payload_bytes);
  if(crc != header.stored_crc) return SC_RECORD_FAILED;
  *payload_bytes = header.payload_bytes;
  return SC_RECORD_FOUND;
}

static uint32_t round_up_to_multiple(uint32_t value, uint32_t unit) {
  return (value + unit - 1) / unit * unit;
}

static void fill_page(uint8_t* page, uint32_t page_bytes, uint32_t page_start,
                      const uint8_t* header, const uint8_t* payload,
                      uint32_t payload_bytes) {
  for(uint32_t i = 0; i < page_bytes; i++) {
    uint32_t at = page_start + i;
    if(at < SC_RECORD_HEADER_BYTES) {
      page[i] = header[at];
    } else if(at - SC_RECORD_HEADER_BYTES < payload_bytes) {
      page[i] = payload[at - SC_RECORD_HEADER_BYTES];
    } else {
      page[i] = ERASED_BYTE;
    }
  }
}

int32_t sc_record_write(const sc_record* record, const uint8_t* payload,
                        uint32_t payload_bytes) {
  if(sc_record_fits(record) == false) return -1;
  if(payload_bytes > sc_record_capacity(record)) return -1;
  if(payload == NULL && payload_bytes > 0) return -1;
  uint32_t newest = 0;
  copy_header newest_header;
  uint32_t target = 0;
  uint32_t sequence = 1;
  switch(find_newest(record, &newest, &newest_header)) {
    case SC_RECORD_FOUND:
      target = COPY_COUNT - 1 - newest;
      sequence = newest_header.sequence + 1;
      break;
    case SC_RECORD_EMPTY:
      break;
    case SC_RECORD_FAILED:
      return -1;
  }
  uint8_t header[SC_RECORD_HEADER_BYTES];
  memcpy(header + MAGIC_AT, record_magic, sizeof record_magic);
  put_little_endian16(header + FORMAT_AT, SC_RECORD_FORMAT);
  put_little_endian16(header + RESERVED_AT, 0);
  put_little_endian32(header + SEQUENCE_AT, sequence);
  put_little_endian32(header + LENGTH_AT, payload_bytes);
  uint32_t crc = sc_record_crc32(0, header, CRC_AT);
  crc = sc_record_crc32(crc, payload, payload_bytes);
  put_little_endian32(header + CRC_AT, crc);

  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, target);
  uint32_t total = SC_RECORD_HEADER_BYTES + payload_bytes;
  if(flash->erase(flash->ctx, start,
                  round_up_to_multiple(total, flash->sector_bytes)) != 0)
    return -1;
  uint8_t page[SC_RECORD_PAGE_MAX];
  uint32_t programmed = round_up_to_multiple(total, flash->page_bytes);
  for(uint32_t at = 0; at < programmed; at += flash->page_bytes) {
    fill_page(page, flash->page_bytes, at, header, payload, payload_bytes);
    if(flash->program(flash->ctx, start + at, page, flash->page_bytes) != 0)
      return -1;
  }
  copy_header written;
  if(check_copy(record, target, &written) != COPY_VALID) return -1;
  if(written.sequence != sequence) return -1;
  return 0;
}

int32_t sc_record_wipe(const sc_record* record) {
  if(sc_record_fits(record) == false) return -1;
  const sc_flash* flash = record->flash;
  uint32_t both = COPY_COUNT * record->copy_bytes;
  if(flash->erase(flash->ctx, record->offset, both) != 0) return -1;
  return 0;
}
