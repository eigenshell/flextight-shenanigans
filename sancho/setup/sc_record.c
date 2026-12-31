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

static copy_check read_copy_header(const sc_record* record, uint32_t copy_index,
                                   copy_header* header,
                                   uint8_t head[SC_RECORD_HEADER_BYTES]) {
  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, copy_index);
  if(flash->read(flash->ctx, start, head, SC_RECORD_HEADER_BYTES) != 0)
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
  return COPY_VALID;
}

static copy_check check_copy_payload(const sc_record* record,
                                     uint32_t copy_index,
                                     const copy_header* header,
                                     const uint8_t head[SC_RECORD_HEADER_BYTES],
                                     uint8_t* payload_or_null) {
  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, copy_index);
  uint32_t crc = sc_record_crc32(0, head, CRC_AT);
  uint8_t chunk[CRC_CHUNK_BYTES];
  uint32_t done = 0;
  while(done < header->payload_bytes) {
    uint32_t piece = header->payload_bytes - done;
    if(piece > sizeof chunk) piece = sizeof chunk;
    uint8_t* landing = payload_or_null != NULL ? payload_or_null + done : chunk;
    uint32_t at = start + SC_RECORD_HEADER_BYTES + done;
    if(flash->read(flash->ctx, at, landing, piece) != 0) return COPY_UNREADABLE;
    crc = sc_record_crc32(crc, landing, piece);
    done += piece;
  }
  if(crc != header->stored_crc) return COPY_INVALID;
  return COPY_VALID;
}

static copy_check check_copy(const sc_record* record, uint32_t copy_index,
                             copy_header* header) {
  uint8_t head[SC_RECORD_HEADER_BYTES];
  copy_check check = read_copy_header(record, copy_index, header, head);
  if(check != COPY_VALID) return check;
  return check_copy_payload(record, copy_index, header, head, NULL);
}

static sc_record_found find_newest(const sc_record* record,
                                   uint32_t* newest_copy_index,
                                   copy_header* header,
                                   uint8_t* payload_or_null,
                                   uint32_t payload_capacity_bytes) {
  copy_header headers[COPY_COUNT];
  uint8_t heads[COPY_COUNT][SC_RECORD_HEADER_BYTES];
  bool is_plausible[COPY_COUNT];
  for(uint32_t copy = 0; copy < COPY_COUNT; copy++) {
    switch(read_copy_header(record, copy, &headers[copy], heads[copy])) {
      case COPY_VALID:
        is_plausible[copy] = true;
        break;
      case COPY_INVALID:
        is_plausible[copy] = false;
        break;
      case COPY_UNREADABLE:
        return SC_RECORD_FAILED;
    }
  }
  uint32_t first = 0;
  if(is_plausible[0] == false) first = 1;
  if(is_plausible[0] &&
     is_plausible[1] &&
     is_sequence_newer_across_wrap(headers[1].sequence, headers[0].sequence))
    first = 1;
  uint32_t newest_first[COPY_COUNT] = {first, COPY_COUNT - 1 - first};
  for(uint32_t turn = 0; turn < COPY_COUNT; turn++) {
    uint32_t copy = newest_first[turn];
    if(is_plausible[copy] == false) continue;
    uint8_t* landing = headers[copy].payload_bytes <= payload_capacity_bytes
                         ? payload_or_null
                         : NULL;
    switch(
      check_copy_payload(record, copy, &headers[copy], heads[copy], landing)) {
      case COPY_VALID:
        *newest_copy_index = copy;
        *header = headers[copy];
        return SC_RECORD_FOUND;
      case COPY_INVALID:
        break;
      case COPY_UNREADABLE:
        return SC_RECORD_FAILED;
    }
  }
  return SC_RECORD_EMPTY;
}

sc_record_found sc_record_locate(const sc_record* record,
                                 uint32_t* payload_offset_in_region_or_0,
                                 uint32_t* payload_bytes_or_0) {
  *payload_offset_in_region_or_0 = 0;
  *payload_bytes_or_0 = 0;
  if(sc_record_fits(record) == false) return SC_RECORD_FAILED;
  uint32_t newest = 0;
  copy_header header;
  sc_record_found found = find_newest(record, &newest, &header, NULL, 0);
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
  sc_record_found found =
    find_newest(record, &newest, &header, payload, payload_capacity_bytes);
  if(found != SC_RECORD_FOUND) return found;
  if(header.payload_bytes > payload_capacity_bytes) return SC_RECORD_FAILED;
  *payload_bytes = header.payload_bytes;
  return SC_RECORD_FOUND;
}

static void fill_header_start(sc_record_writer* writer) {
  uint8_t* header = writer->header_page;
  memcpy(header + MAGIC_AT, record_magic, sizeof record_magic);
  put_little_endian16(header + FORMAT_AT, SC_RECORD_FORMAT);
  put_little_endian16(header + RESERVED_AT, 0);
  put_little_endian32(header + SEQUENCE_AT, writer->sequence);
  put_little_endian32(header + LENGTH_AT, writer->payload_bytes);
}

static int32_t fail_writer(sc_record_writer* writer) {
  writer->has_failed = true;
  return -1;
}

int32_t sc_record_write_start(sc_record_writer* writer,
                              const sc_record* record) {
  memset(writer, 0, sizeof *writer);
  writer->record = *record;
  if(sc_record_fits(record) == false) return -1;
  uint32_t newest = 0;
  copy_header newest_header;
  writer->copy_index = 0;
  writer->sequence = 1;
  switch(find_newest(record, &newest, &newest_header, NULL, 0)) {
    case SC_RECORD_FOUND:
      writer->copy_index = COPY_COUNT - 1 - newest;
      writer->sequence = newest_header.sequence + 1;
      break;
    case SC_RECORD_EMPTY:
      break;
    case SC_RECORD_FAILED:
      return -1;
  }
  writer->copy_start = get_copy_start(record, writer->copy_index);
  memset(writer->header_page, ERASED_BYTE, sizeof writer->header_page);
  memset(writer->filling_page, ERASED_BYTE, sizeof writer->filling_page);
  writer->is_open = true;
  return 0;
}

static int32_t erase_each_sector_up_to(sc_record_writer* writer,
                                       uint32_t at_in_copy) {
  const sc_flash* flash = writer->record.flash;
  while(writer->erased_bytes <= at_in_copy) {
    if(flash->erase(flash->ctx, writer->copy_start + writer->erased_bytes,
                    flash->sector_bytes) != 0)
      return -1;
    writer->erased_bytes += flash->sector_bytes;
  }
  return 0;
}

static int32_t program_the_filling_page(sc_record_writer* writer,
                                        uint32_t page_start_in_copy) {
  const sc_flash* flash = writer->record.flash;
  if(erase_each_sector_up_to(writer, page_start_in_copy) != 0) return -1;
  if(flash->program(flash->ctx, writer->copy_start + page_start_in_copy,
                    writer->filling_page, flash->page_bytes) != 0)
    return -1;
  memset(writer->filling_page, ERASED_BYTE, flash->page_bytes);
  return 0;
}

int32_t sc_record_write_add(sc_record_writer* writer, const uint8_t* bytes,
                            uint32_t length) {
  if(writer->is_open == false || writer->has_failed) return -1;
  if(bytes == NULL && length > 0) return fail_writer(writer);
  uint32_t room = sc_record_capacity(&writer->record) - writer->payload_bytes;
  if(length > room) return fail_writer(writer);
  writer->sent_payload_crc =
    sc_record_crc32(writer->sent_payload_crc, bytes, length);
  uint32_t page_bytes = writer->record.flash->page_bytes;
  for(uint32_t i = 0; i < length; i++) {
    uint32_t at = SC_RECORD_HEADER_BYTES + writer->payload_bytes;
    uint32_t in_page = at % page_bytes;
    uint32_t page_start = at - in_page;
    bool is_the_header_page = page_start == 0;
    uint8_t* page =
      is_the_header_page ? writer->header_page : writer->filling_page;
    page[in_page] = bytes[i];
    writer->payload_bytes++;
    bool is_page_full = in_page == page_bytes - 1;
    if(is_the_header_page == false &&
       is_page_full &&
       program_the_filling_page(writer, page_start) != 0)
      return fail_writer(writer);
  }
  return 0;
}

static uint32_t smaller(uint32_t first, uint32_t second) {
  return first < second ? first : second;
}

static int32_t read_back_the_payload(sc_record_writer* writer,
                                     uint32_t* record_crc_out) {
  const sc_flash* flash = writer->record.flash;
  uint32_t total = SC_RECORD_HEADER_BYTES + writer->payload_bytes;
  uint32_t header_page_end = smaller(total, flash->page_bytes);
  const uint8_t* in_the_header_page =
    writer->header_page + SC_RECORD_HEADER_BYTES;
  uint32_t in_the_header_page_bytes = header_page_end - SC_RECORD_HEADER_BYTES;
  uint32_t record_crc = sc_record_crc32(0, writer->header_page, CRC_AT);
  record_crc =
    sc_record_crc32(record_crc, in_the_header_page, in_the_header_page_bytes);
  uint32_t landed_payload_crc =
    sc_record_crc32(0, in_the_header_page, in_the_header_page_bytes);
  uint8_t chunk[CRC_CHUNK_BYTES];
  for(uint32_t at = header_page_end; at < total;) {
    uint32_t piece = smaller(total - at, sizeof chunk);
    if(flash->read(flash->ctx, writer->copy_start + at, chunk, piece) != 0)
      return -1;
    record_crc = sc_record_crc32(record_crc, chunk, piece);
    landed_payload_crc = sc_record_crc32(landed_payload_crc, chunk, piece);
    at += piece;
  }
  if(landed_payload_crc != writer->sent_payload_crc) return -1;
  *record_crc_out = record_crc;
  return 0;
}

int32_t sc_record_write_finish(sc_record_writer* writer) {
  if(writer->is_open == false) return -1;
  writer->is_open = false;
  if(writer->has_failed) return -1;
  const sc_flash* flash = writer->record.flash;
  uint32_t total = SC_RECORD_HEADER_BYTES + writer->payload_bytes;
  uint32_t in_last_page = total % flash->page_bytes;
  uint32_t last_page_start = total - in_last_page;
  if(last_page_start != 0 &&
     in_last_page != 0 &&
     program_the_filling_page(writer, last_page_start) != 0)
    return -1;
  if(erase_each_sector_up_to(writer, 0) != 0) return -1;
  fill_header_start(writer);
  uint32_t record_crc = 0;
  if(read_back_the_payload(writer, &record_crc) != 0) return -1;
  put_little_endian32(writer->header_page + CRC_AT, record_crc);
  if(flash->program(flash->ctx, writer->copy_start, writer->header_page,
                    flash->page_bytes) != 0)
    return -1;
  copy_header written;
  if(check_copy(&writer->record, writer->copy_index, &written) != COPY_VALID)
    return -1;
  if(written.sequence != writer->sequence) return -1;
  return 0;
}

void sc_record_write_abort(sc_record_writer* writer) {
  writer->is_open = false;
}

int32_t sc_record_write(const sc_record* record, const uint8_t* payload,
                        uint32_t payload_bytes) {
  return sc_record_write_in_two(record, payload, payload_bytes, NULL, 0);
}

int32_t sc_record_write_in_two(const sc_record* record, const uint8_t* first,
                               uint32_t first_bytes, const uint8_t* then,
                               uint32_t then_bytes) {
  sc_record_writer writer;
  if(sc_record_write_start(&writer, record) != 0) return -1;
  if(sc_record_write_add(&writer, first, first_bytes) != 0 ||
     sc_record_write_add(&writer, then, then_bytes) != 0) {
    sc_record_write_abort(&writer);
    return -1;
  }
  return sc_record_write_finish(&writer);
}

int32_t sc_record_wipe(const sc_record* record) {
  if(sc_record_fits(record) == false) return -1;
  const sc_flash* flash = record->flash;
  uint32_t both = COPY_COUNT * record->copy_bytes;
  if(flash->erase(flash->ctx, record->offset, both) != 0) return -1;
  return 0;
}

int32_t sc_record_wipe_if_stored(const sc_record* record) {
  uint32_t at, length;
  if(sc_record_locate(record, &at, &length) != SC_RECORD_FOUND) return 0;
  return sc_record_wipe(record);
}
