/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dng_stream.h"
#include "ft_flatfield.h"
#include "ft_geom.h"
#include "test/ftest.h"

#define ODD_HEADER_CHUNK_BYTES 97

#define CALIBRATION_LINES 250
#define LAMP_WHITE_FROM_LINE 185
#define LAMP_RISE_LINE_PERCENT 87
#define PIXELS_PER_LINE 48
#define DESCRIPTOR_FIRST_PIXEL 5
#define PPI 3150
#define CCD_LEAD_IN_PIXELS 144
#define BIN1_SCANNED_LINES 60
#define BIN2_SCANNED_LINES 40
#define DATE_TIME "2026:11:17 12:00:00"
#define SAMPLES_PER_PIXEL 3
#define SAMPLE_BYTES 2
#define LINE_VALUES (PIXELS_PER_LINE * SAMPLES_PER_PIXEL)
#define LINE_BYTES (LINE_VALUES * SAMPLE_BYTES)

#define FNV1A64_OFFSET_BASIS 0xcbf29ce484222325ull
#define FNV1A64_PRIME 0x100000001b3ull
#define CRC32_REVERSED_POLYNOMIAL 0xEDB88320u

static uint8_t g_core[FT_FLATFIELD_CORE_BYTES_MAX] __attribute__((aligned(4)));
static uint8_t g_ring[FT_FLATFIELD_RING_BYTES_MAX] __attribute__((aligned(4)));

static uint16_t calibration_value(uint32_t line, uint32_t index) {
  uint32_t dark = 300 + (index * 7) % 40 + (line & 1);
  uint32_t white = 2700 + (index * 13) % 900 + (line % 3);
  uint32_t value_at_most_3601 = dark;
  if(line == LAMP_WHITE_FROM_LINE) {
    value_at_most_3601 = dark + (white - dark) * LAMP_RISE_LINE_PERCENT / 100;
  }
  if(line > LAMP_WHITE_FROM_LINE) value_at_most_3601 = white;
  return (uint16_t)value_at_most_3601;
}

static uint16_t image_value(uint32_t line, uint32_t index, uint32_t bin) {
  uint32_t value_below_4250 =
    250 + (line * 131 + index * 977 + bin * 17) % 4000;
  return (uint16_t)value_below_4250;
}

static void put_little_endian16(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)(value & 0xff);
  bytes[1] = (uint8_t)(value >> 8);
}

static uint32_t compute_crc32(const uint8_t* bytes, size_t length) {
  uint32_t value = 0xFFFFFFFFu;
  for(size_t i = 0; i < length; i++) {
    value ^= bytes[i];
    for(uint32_t bit = 0; bit < 8; bit++) {
      value = (value & 1) == 1 ? CRC32_REVERSED_POLYNOMIAL ^ (value >> 1)
                               : value >> 1;
    }
  }
  return value ^ 0xFFFFFFFFu;
}

static uint64_t compute_fnv1a64(const uint8_t* bytes, size_t length) {
  uint64_t hash = FNV1A64_OFFSET_BASIS;
  for(size_t i = 0; i < length; i++) {
    hash ^= bytes[i];
    hash *= FNV1A64_PRIME;
  }
  return hash;
}

static int ccd_pixel_of_output_pixel(int output_pixel, uint32_t bin) {
  return (output_pixel + DESCRIPTOR_FIRST_PIXEL) * (int)bin +
         CCD_LEAD_IN_PIXELS;
}

static void test_window_dng_matches_the_archive_bytes(uint32_t bin,
                                                      uint32_t scanned_lines,
                                                      uint64_t want_length,
                                                      uint32_t want_crc32,
                                                      uint64_t want_fnv1a64) {
  char description[256];
  snprintf(description, sizeof description,
           "holder=ref holder_type=24x217 ppi=%d bin=%u strip=ref "
           "emulsion=generic-neg frame=0",
           PPI, (unsigned)bin);
  const int red_faulty_output_pixel = 4;
  const int blue_faulty_output_pixels[2] = {9, 10};
  char faulty_pixels_table[256];
  int faulty_length = snprintf(
    faulty_pixels_table, sizeof faulty_pixels_table,
    "Faul Pixs\n100\t0\n%d\t+999\n100\t0\n100\t0\n%d\t+999\n%d\t+999\n",
    ccd_pixel_of_output_pixel(red_faulty_output_pixel, bin),
    ccd_pixel_of_output_pixel(blue_faulty_output_pixels[0], bin),
    ccd_pixel_of_output_pixel(blue_faulty_output_pixels[1], bin));

  ft_flatfield flatfield;
  ft_err error;
  CHECK(ft_flatfield_init(&flatfield, g_core, sizeof g_core, g_ring,
                          sizeof g_ring, PIXELS_PER_LINE, bin,
                          DESCRIPTOR_FIRST_PIXEL, &error) == 0);
  CHECK(faulty_length > 0 &&
        (size_t)faulty_length < sizeof faulty_pixels_table);
  ft_flatfield_faulty_pixels(&flatfield, (const uint8_t*)faulty_pixels_table,
                             (uint32_t)faulty_length);
  uint8_t line_bytes[LINE_BYTES];
  for(uint32_t l = 0; l < CALIBRATION_LINES; l++) {
    for(uint32_t i = 0; i < LINE_VALUES; i++) {
      put_little_endian16(line_bytes + SAMPLE_BYTES * i,
                          calibration_value(l, i));
    }
    CHECK(ft_flatfield_calibration_line(&flatfield, line_bytes, LINE_BYTES,
                                        &error) == 0);
  }
  CHECK(ft_flatfield_calibration_done(&flatfield, &error) == 0);

  uint32_t withheld_by_realign = 2 * (FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / bin);
  ft_dng_stream_info info = {PIXELS_PER_LINE,
                             scanned_lines - withheld_by_realign,
                             PPI,
                             description,
                             DATE_TIME,
                             FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
                             NULL};
  ft_dng_stream dng;
  CHECK(ft_dng_stream_init(&dng, &info, &error) == 0);
  uint32_t header = ft_dng_stream_header_length(&dng);
  uint64_t total = header + (uint64_t)dng.row_bytes * dng.height;
  CHECK(total == want_length);
  uint8_t* got = malloc(total);
  CHECK(got != NULL);
  for(uint32_t at = 0; at < header; at += ODD_HEADER_CHUNK_BYTES) {
    uint32_t n = header - at < ODD_HEADER_CHUNK_BYTES ? header - at
                                                      : ODD_HEADER_CHUNK_BYTES;
    ft_dng_stream_read_header(&dng, at, got + at, n);
  }
  uint64_t at = header;
  for(uint32_t l = 0; l < scanned_lines; l++) {
    for(uint32_t i = 0; i < LINE_VALUES; i++) {
      put_little_endian16(line_bytes + SAMPLE_BYTES * i,
                          image_value(l, i, bin));
    }
    int32_t ready =
      ft_flatfield_image_line(&flatfield, line_bytes, LINE_BYTES, &error);
    CHECK(ready >= 0);
    if(ready == 0) continue;
    ft_dng_stream_read_row(flatfield.corrected_line, 0, got + at,
                           dng.row_bytes);
    at += dng.row_bytes;
  }
  CHECK(at == total);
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
  test_window_dng_matches_the_archive_bytes(1, BIN1_SCANNED_LINES, 11024,
                                            0xdeae9257, 0xb8f1bd1813130ab4ull);
  test_window_dng_matches_the_archive_bytes(2, BIN2_SCANNED_LINES, 8720,
                                            0xab5c92c0, 0xe1e3c85a35837e25ull);
  return TEST_DONE();
}
