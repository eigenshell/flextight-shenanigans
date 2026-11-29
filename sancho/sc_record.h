/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_RECORD_H
#define SC_RECORD_H

/* A power-safe record on flash: two copies, A then B, each starting
 * with a header. A write goes to the older (or broken) copy, so a power
 * cut mid-write leaves the newer one whole; a read returns the newest
 * copy whose CRC holds. The config record (sc_config.h) and, later,
 * Part C's scanner section use it. Portable: no heap, no stdio, every
 * header byte placed by hand (little-endian).
 *
 * Header, SC_RECORD_HEADER_BYTES, then the payload:
 *
 *   0   magic "SCRD"
 *   4   format version, 16 bits (1)
 *   6   reserved, 16 bits (0)
 *   8   sequence, 32 bits: one more than the other copy's at its write
 *   12  payload bytes, 32 bits
 *   16  CRC-32 (IEEE 802.3, as zlib's crc32) of bytes 0..15 and the
 *       payload
 */

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

/* the header's bytes (the table above) */
#define SC_RECORD_HEADER_BYTES 20
/* the header layout this file writes and reads */
#define SC_RECORD_FORMAT 1
/* the largest flash program unit a record can be written with (the
 * RP2350's is 256) */
#define SC_RECORD_PAGE_MAX 256

/* Where a record lives. */
typedef struct sc_record {
  /* the flash region holding it */
  const sc_flash* flash;
  /* copy A's first byte in the region, a multiple of sector_bytes; copy
   * B starts at offset + copy_bytes */
  uint32_t offset;
  /* each copy's bytes, header included: a multiple of sector_bytes */
  uint32_t copy_bytes;
} sc_record;

/* What sc_record_read found. */
typedef enum sc_record_found {
  /* the newest valid copy's payload is in the caller's buffer */
  SC_RECORD_FOUND,
  /* neither copy is valid (never written, wiped, or both broken) */
  SC_RECORD_EMPTY,
  /* the flash failed, the place does not fit the flash
   * (sc_record_fits), or the payload is longer than the buffer */
  SC_RECORD_FAILED
} sc_record_found;

/* true when record's place fits its flash: both copies inside the
 * region, on sector boundaries, page_bytes at most SC_RECORD_PAGE_MAX
 * and dividing sector_bytes, room for the header */
bool sc_record_fits(const sc_record* record);

/* the longest payload one copy can hold (0 when it does not fit) */
uint32_t sc_record_capacity(const sc_record* record);

/* Reads the newest valid copy's payload.
 * payload   receives it
 * capacity  payload's bytes
 * length    receives the payload's bytes (0 unless found)
 * Returns what it found. */
sc_record_found sc_record_read(const sc_record* record, uint8_t* payload,
                               uint32_t capacity, uint32_t* length);

/* Where the newest valid copy's payload lies, without reading it out
 * (a platform whose flash is mapped reads it in place: the Pico's XIP).
 * at receives its offset in the region, length its bytes (both 0
 * unless found). The CRC was checked in the find; a later write to the
 * record may replace the copy, so read it before the next write.
 * Returns what it found. */
sc_record_found sc_record_locate(const sc_record* record, uint32_t* at,
                                 uint32_t* length);

/* Writes payload as the record's next copy: erases the older (or
 * broken) copy, programs header and payload, reads it back. The other
 * copy is never touched.
 * Returns 0, or -1 (the place does not fit, length is over
 * sc_record_capacity, or the flash failed: the previous record stays
 * readable). */
int32_t sc_record_write(const sc_record* record, const uint8_t* payload,
                        uint32_t length);

/* Erases both copies, header and payload. Returns 0, or -1 (the place
 * does not fit, or the flash failed). */
int32_t sc_record_wipe(const sc_record* record);

/* CRC-32 (IEEE 802.3, reflected, as zlib's crc32): crc is the CRC of
 * the bytes so far (0 to start), so a long run can go in pieces.
 * Returns the CRC including data. */
uint32_t sc_record_crc32(uint32_t crc, const uint8_t* data, uint32_t length);

#endif
