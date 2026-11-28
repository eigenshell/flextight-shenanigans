/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_flatfield + ft_dng_stream give, byte for byte, the DNG Sancho's
 * archive wrote for the same lines: the whole window as one DNG,
 * Orientation 5, the same description and date. Fed in odd header
 * chunks as a writer reads them.
 *
 * The inputs are synthetic and made here, with the formulas of the
 * generator that ran them once through Sancho's sc_archive as of
 * 8ada137^ (the commit before 8ada137, which removed it; one-scan-path
 * plan, task A1; the generator lives in the private notes). Each DNG is
 * pinned by its length, CRC-32 and FNV-1a 64 from that run.
 *
 *   test/test_dng_reference */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dng_stream.h"
#include "ft_flatfield.h"
#include "ft_geom.h"
#include "test/ftest.h"

/* a header chunk that does not divide anything evenly */
#define HEADER_CHUNK 97

/* the calibration lines a scan sends (200 + 50) */
#define CALIBRATION_LINES 250
/* the line where the lamp's white starts (dark before, as a scan) */
#define WHITE_FROM_LINE 185
/* pixels per line and the descriptor's first pixel (@14) */
#define PIXELS 48
#define FIRST_PIXEL 5
#define PPI 3150
/* the CCD pixel of output pixel p at bin b is (p + first) x b + this */
#define CCD_LEAD_IN 144
/* the image lines of each set: 2k of them are withheld by the realign */
#define BIN1_LINES 60
#define BIN2_LINES 40
#define DATE_TIME "2026:11:17 12:00:00"
/* bytes per sample: little-endian u16; three samples per pixel */
#define SAMPLE_BYTES 2
#define LINE_VALUES (PIXELS * 3)
#define LINE_BYTES (LINE_VALUES * SAMPLE_BYTES)

/* FNV-1a 64's offset basis and prime */
#define FNV1A64_OFFSET 0xcbf29ce484222325ull
#define FNV1A64_PRIME 0x100000001b3ull
/* the polynomial of CRC-32 (as zlib's), bit-reversed */
#define CRC32_POLYNOMIAL 0xEDB88320u

static uint8_t g_core[FT_FLATFIELD_CORE_BYTES_MAX] __attribute__((aligned(4)));
static uint8_t g_ring[FT_FLATFIELD_RING_BYTES_MAX] __attribute__((aligned(4)));

/* one value of calibration line `line`, sample `index`: dark, then one
 * line 87 % up, then white */
static uint16_t calibration_value(uint32_t line, uint32_t index) {
  uint32_t dark = 300 + (index * 7) % 40 + (line & 1);
  uint32_t white = 2700 + (index * 13) % 900 + (line % 3);
  uint32_t value = dark;
  if(line == WHITE_FROM_LINE) value = dark + (white - dark) * 87 / 100;
  if(line > WHITE_FROM_LINE) value = white;
  /* safe: at most 2700 + 899 + 2 */
  return (uint16_t)value;
}

/* one value of image line `line`, sample `index`: a spread of levels */
static uint16_t image_value(uint32_t line, uint32_t index, uint32_t bin) {
  /* safe: at most 250 + 3999 */
  return (uint16_t)(250 + (line * 131 + index * 977 + bin * 17) % 4000);
}

/* one value into bytes, little-endian */
static void put_value(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)(value & 0xff);
  bytes[1] = (uint8_t)(value >> 8);
}

/* CRC-32 over length bytes, kept inverted while it runs; one step per
 * bit: shift right, XOR the polynomial in when the bit out was 1 */
static uint32_t compute_crc32(const uint8_t* bytes, size_t length) {
  uint32_t value = 0xFFFFFFFFu;
  for(size_t i = 0; i < length; i++) {
    value ^= bytes[i];
    for(uint32_t bit = 0; bit < 8; bit++) {
      value = (value & 1) == 1 ? CRC32_POLYNOMIAL ^ (value >> 1) : value >> 1;
    }
  }
  return value ^ 0xFFFFFFFFu;
}

/* FNV-1a 64 over length bytes */
static uint64_t compute_fnv1a64(const uint8_t* bytes, size_t length) {
  uint64_t hash = FNV1A64_OFFSET;
  for(size_t i = 0; i < length; i++) {
    hash ^= bytes[i];
    hash *= FNV1A64_PRIME;
  }
  return hash;
}

static void check_set(uint32_t bin, uint32_t lines, uint64_t want_length,
                      uint32_t want_crc32, uint64_t want_fnv1a64) {
  char description[256];
  snprintf(description, sizeof description,
           "holder=ref holder_type=24x217 ppi=%d bin=%u strip=ref "
           "emulsion=generic-neg frame=0",
           PPI, (unsigned)bin);
  /* Faul Pixs: output pixel 4 in red; pixels 9 and 10 in blue */
  char faulty[256];
  int faulty_length = snprintf(
    faulty, sizeof faulty,
    "Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n%d\t+999\n",
    (4 + FIRST_PIXEL) * (int)bin + CCD_LEAD_IN,
    (9 + FIRST_PIXEL) * (int)bin + CCD_LEAD_IN,
    (10 + FIRST_PIXEL) * (int)bin + CCD_LEAD_IN);

  ft_flatfield flatfield;
  ft_err error;
  CHECK(ft_flatfield_init(&flatfield, g_core, sizeof g_core, g_ring,
                          sizeof g_ring, PIXELS, bin, FIRST_PIXEL,
                          &error) == 0);
  /* safe: the table is under 256 bytes */
  ft_flatfield_faulty_pixels(&flatfield, (const uint8_t*)faulty,
                             (uint32_t)faulty_length);
  uint8_t line_bytes[LINE_BYTES];
  for(uint32_t l = 0; l < CALIBRATION_LINES; l++) {
    for(uint32_t i = 0; i < LINE_VALUES; i++) {
      put_value(line_bytes + SAMPLE_BYTES * i, calibration_value(l, i));
    }
    CHECK(ft_flatfield_calibration_line(&flatfield, line_bytes, LINE_BYTES,
                                        &error) == 0);
  }
  CHECK(ft_flatfield_calibration_done(&flatfield, &error) == 0);

  uint32_t withheld = 2 * (FT_CCD_ROW_SPACING_LINES / bin);
  ft_dng_stream_info info = {PIXELS,    lines - withheld,
                             PPI,       description,
                             DATE_TIME, FT_DNG_STREAM_SCAN_ORIENTATION,
                             NULL};
  ft_dng_stream dng;
  CHECK(ft_dng_stream_init(&dng, &info, &error) == 0);
  uint32_t header = ft_dng_stream_header_length(&dng);
  uint64_t total = header + (uint64_t)dng.row_bytes * dng.height;
  CHECK(total == want_length);
  uint8_t* got = malloc(total);
  CHECK(got != NULL);
  for(uint32_t at = 0; at < header; at += HEADER_CHUNK) {
    uint32_t n = header - at < HEADER_CHUNK ? header - at : HEADER_CHUNK;
    ft_dng_stream_read_header(&dng, at, got + at, n);
  }
  uint64_t at = header;
  for(uint32_t l = 0; l < lines; l++) {
    for(uint32_t i = 0; i < LINE_VALUES; i++) {
      put_value(line_bytes + SAMPLE_BYTES * i, image_value(l, i, bin));
    }
    int32_t ready =
      ft_flatfield_image_line(&flatfield, line_bytes, LINE_BYTES, &error);
    CHECK(ready >= 0);
    if(ready == 0) continue;
    ft_dng_stream_read_row(flatfield.line, 0, got + at, dng.row_bytes);
    at += dng.row_bytes;
  }
  CHECK(at == total);
  /* safe: the file is a few KB */
  uint32_t crc32 = compute_crc32(got, (size_t)total);
  uint64_t fnv1a64 = compute_fnv1a64(got, (size_t)total);
  CHECK(crc32 == want_crc32);
  CHECK(fnv1a64 == want_fnv1a64);
  printf("bin%u: %llu B, crc32 %08x, fnv1a64 %016llx\n", (unsigned)bin,
         (unsigned long long)total, (unsigned)crc32,
         (unsigned long long)fnv1a64);
  free(got);
}

int main(void) {
  check_set(1, BIN1_LINES, 11032, 0x41b625f9, 0x2ee150f493ad237dull);
  check_set(2, BIN2_LINES, 8728, 0x3a5ed7b3, 0x5e30f43a7bd84950ull);
  return TEST_DONE();
}
