/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_record.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* bytes CRC'd per flash read when checking a copy (on the stack) */
#define CHUNK_BYTES 64
/* where each header field sits (the table in sc_record.h) */
#define MAGIC_AT 0
#define FORMAT_AT 4
#define RESERVED_AT 6
#define SEQUENCE_AT 8
#define LENGTH_AT 12
#define CRC_AT 16
/* the CRC-32 polynomial, bit-reversed (IEEE 802.3, as zlib's) */
#define CRC32_POLYNOMIAL 0xEDB88320u
/* what erased NOR flash reads as */
#define ERASED_BYTE 0xFF
/* copies A and B */
#define COPIES 2

static const uint8_t record_magic[4] = {'S', 'C', 'R', 'D'};

/* A copy's header fields, read back. */
typedef struct copy_header {
  /* one more than the other copy's when it was written */
  uint32_t sequence;
  /* the payload's bytes */
  uint32_t length;
  /* the CRC the header promises */
  uint32_t crc;
} copy_header;

/* What one copy holds. */
typedef enum copy_check {
  /* magic, format and CRC all hold */
  COPY_VALID,
  /* erased, half written or damaged */
  COPY_INVALID,
  /* the flash failed to read */
  COPY_UNREADABLE
} copy_check;

/* Little-endian: the lowest byte first, whatever the CPU's own order.
 * ">> 8" moves the next byte down into the bottom 8 bits; the cast keeps
 * only those. */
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

/* The reverse: each byte shifted up to its place, ORed together. */
static uint16_t get_little_endian16(const uint8_t* at) {
  return (uint16_t)(at[0] | (at[1] << 8));
}

static uint32_t get_little_endian32(const uint8_t* at) {
  return (uint32_t)at[0] |
         ((uint32_t)at[1] << 8) |
         ((uint32_t)at[2] << 16) |
         ((uint32_t)at[3] << 24);
}

uint32_t sc_record_crc32(uint32_t crc, const uint8_t* data, uint32_t length) {
  /* zlib's convention: the register runs with every bit flipped (~), so
   * a CRC so far can be handed back in and the result chains */
  crc = ~crc;
  for(uint32_t i = 0; i < length; i++) {
    crc = crc ^ data[i];
    for(uint32_t bit = 0; bit < 8; bit++) {
      /* the reflected form: shift right, and when the bit that falls
       * out is 1, XOR the polynomial in */
      if((crc & 1u) == 1u) {
        crc = (crc >> 1) ^ CRC32_POLYNOMIAL;
      } else {
        crc = crc >> 1;
      }
    }
  }
  return ~crc;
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
  /* both copies inside the region, checked by subtracting so a large
   * offset cannot wrap the sum round past 0xFFFFFFFF */
  if(record->offset > flash->size) return false;
  uint32_t room = flash->size - record->offset;
  if(room / COPIES < record->copy_bytes) return false;
  return true;
}

uint32_t sc_record_capacity(const sc_record* record) {
  if(sc_record_fits(record) == false) return 0;
  return record->copy_bytes - SC_RECORD_HEADER_BYTES;
}

/* the first byte of copy (0 = A, 1 = B) in the region */
static uint32_t get_copy_start(const sc_record* record, uint32_t copy) {
  return record->offset + copy * record->copy_bytes;
}

/* true when sequence a was written after b. The difference, taken
 * unsigned, wraps the same way the counter does: "a little ahead"
 * (below half the range) is newer, so 0 follows 0xFFFFFFFF. */
static bool is_sequence_newer(uint32_t a, uint32_t b) {
  uint32_t ahead = a - b;
  return ahead != 0 && ahead < 0x80000000u;
}

/* Reads copy's header into header and CRCs the copy in small pieces
 * (no buffer the size of the payload). */
static copy_check check_copy(const sc_record* record, uint32_t copy,
                             copy_header* header) {
  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, copy);
  uint8_t head[SC_RECORD_HEADER_BYTES];
  if(flash->read(flash->ctx, start, head, sizeof head) != 0)
    return COPY_UNREADABLE;
  if(memcmp(head + MAGIC_AT, record_magic, sizeof record_magic) != 0)
    return COPY_INVALID;
  if(get_little_endian16(head + FORMAT_AT) != SC_RECORD_FORMAT)
    return COPY_INVALID;
  header->sequence = get_little_endian32(head + SEQUENCE_AT);
  header->length = get_little_endian32(head + LENGTH_AT);
  header->crc = get_little_endian32(head + CRC_AT);
  if(header->length > record->copy_bytes - SC_RECORD_HEADER_BYTES)
    return COPY_INVALID;
  /* the CRC covers the header up to the CRC field, then the payload */
  uint32_t crc = sc_record_crc32(0, head, CRC_AT);
  uint8_t chunk[CHUNK_BYTES];
  uint32_t done = 0;
  while(done < header->length) {
    uint32_t piece = header->length - done;
    if(piece > sizeof chunk) piece = sizeof chunk;
    uint32_t at = start + SC_RECORD_HEADER_BYTES + done;
    if(flash->read(flash->ctx, at, chunk, piece) != 0) return COPY_UNREADABLE;
    crc = sc_record_crc32(crc, chunk, piece);
    done += piece;
  }
  if(crc != header->crc) return COPY_INVALID;
  return COPY_VALID;
}

/* The newest valid copy: newest receives 0 (A) or 1 (B) and header its
 * fields. FOUND, EMPTY (neither valid) or FAILED (a read failed). */
static sc_record_found find_newest(const sc_record* record, uint32_t* newest,
                                   copy_header* header) {
  copy_header headers[COPIES];
  bool is_valid[COPIES];
  for(uint32_t copy = 0; copy < COPIES; copy++) {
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
     is_sequence_newer(headers[1].sequence, headers[0].sequence))
    pick = 1;
  *newest = pick;
  *header = headers[pick];
  return SC_RECORD_FOUND;
}

sc_record_found sc_record_locate(const sc_record* record, uint32_t* at,
                                 uint32_t* length) {
  *at = 0;
  *length = 0;
  if(sc_record_fits(record) == false) return SC_RECORD_FAILED;
  uint32_t newest = 0;
  copy_header header;
  sc_record_found found = find_newest(record, &newest, &header);
  if(found != SC_RECORD_FOUND) return found;
  *at = get_copy_start(record, newest) + SC_RECORD_HEADER_BYTES;
  *length = header.length;
  return SC_RECORD_FOUND;
}

sc_record_found sc_record_read(const sc_record* record, uint8_t* payload,
                               uint32_t capacity, uint32_t* length) {
  *length = 0;
  if(sc_record_fits(record) == false) return SC_RECORD_FAILED;
  uint32_t newest = 0;
  copy_header header;
  sc_record_found found = find_newest(record, &newest, &header);
  if(found != SC_RECORD_FOUND) return found;
  if(header.length > capacity) return SC_RECORD_FAILED;
  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, newest);
  uint8_t head[SC_RECORD_HEADER_BYTES];
  if(flash->read(flash->ctx, start, head, sizeof head) != 0)
    return SC_RECORD_FAILED;
  if(header.length > 0 &&
     flash->read(flash->ctx, start + SC_RECORD_HEADER_BYTES, payload,
                 header.length) != 0)
    return SC_RECORD_FAILED;
  /* the copy was checked a moment ago; check again what actually
   * landed in payload, so a read glitch is never handed on */
  uint32_t crc = sc_record_crc32(0, head, CRC_AT);
  crc = sc_record_crc32(crc, payload, header.length);
  if(crc != header.crc) return SC_RECORD_FAILED;
  *length = header.length;
  return SC_RECORD_FOUND;
}

/* round value up to the next multiple of unit (unit > 0) */
static uint32_t round_up(uint32_t value, uint32_t unit) {
  return (value + unit - 1) / unit * unit;
}

/* One program page of the copy being written: the bytes of header,
 * then payload, then erased bytes, from page_start on. */
static void fill_page(uint8_t* page, uint32_t page_bytes, uint32_t page_start,
                      const uint8_t* header, const uint8_t* payload,
                      uint32_t length) {
  for(uint32_t i = 0; i < page_bytes; i++) {
    uint32_t at = page_start + i;
    if(at < SC_RECORD_HEADER_BYTES) {
      page[i] = header[at];
    } else if(at - SC_RECORD_HEADER_BYTES < length) {
      page[i] = payload[at - SC_RECORD_HEADER_BYTES];
    } else {
      page[i] = ERASED_BYTE;
    }
  }
}

int32_t sc_record_write(const sc_record* record, const uint8_t* payload,
                        uint32_t length) {
  if(sc_record_fits(record) == false) return -1;
  if(length > sc_record_capacity(record)) return -1;
  if(payload == NULL && length > 0) return -1;
  uint32_t newest = 0;
  copy_header newest_header;
  uint32_t target = 0;
  uint32_t sequence = 1;
  switch(find_newest(record, &newest, &newest_header)) {
    case SC_RECORD_FOUND:
      /* the other copy: older, or broken */
      target = COPIES - 1 - newest;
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
  put_little_endian32(header + LENGTH_AT, length);
  uint32_t crc = sc_record_crc32(0, header, CRC_AT);
  crc = sc_record_crc32(crc, payload, length);
  put_little_endian32(header + CRC_AT, crc);

  const sc_flash* flash = record->flash;
  uint32_t start = get_copy_start(record, target);
  uint32_t total = SC_RECORD_HEADER_BYTES + length;
  /* only the sectors the new copy uses: the read bounds itself by the
   * header's length, so stale bytes after it never count */
  if(flash->erase(flash->ctx, start, round_up(total, flash->sector_bytes)) != 0)
    return -1;
  uint8_t page[SC_RECORD_PAGE_MAX];
  uint32_t programmed = round_up(total, flash->page_bytes);
  for(uint32_t at = 0; at < programmed; at += flash->page_bytes) {
    fill_page(page, flash->page_bytes, at, header, payload, length);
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
  uint32_t both = COPIES * record->copy_bytes;
  if(flash->erase(flash->ctx, record->offset, both) != 0) return -1;
  return 0;
}
