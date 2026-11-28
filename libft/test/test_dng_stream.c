/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_dng_stream (moved from sancho/test/test_dng.c): a file built from
 * its header generator and rows parses with libft's ft_parse_dng (the
 * reference reader), pixels and tags equal; multi-strip arrays right;
 * over 4 GB refused. The reader refuses what is not such a file, with the
 * reason, never a crash. The header alone (ft_parse_dng_header, the
 * viewer's re-render) gives the same layout from the header's bytes
 * only. (The bytes themselves: test_dng_reference.) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dng.h"
#include "ft_dng_stream.h"
#include "ft_endian.h"
#include "ft_image.h"
#include "test/ftest.h"

static uint8_t* build(uint32_t width, uint32_t height, ft_dng_stream* dng,
                      uint64_t* total) {
  ft_dng_stream_info info = {width,
                             height,
                             6300,
                             "holder=h1 film=bw ppi=6300 bin=1 frame=3",
                             "2026:11:15 10:00:00",
                             FT_DNG_STREAM_SCAN_ORIENTATION,
                             NULL};
  ft_err reason;
  CHECK(ft_dng_stream_init(dng, &info, &reason) == 0);
  uint32_t header = ft_dng_stream_header_length(dng);
  *total = header + (uint64_t)dng->row_bytes * dng->height;
  uint8_t* file = malloc(*total);
  /* in odd chunks, as a sender reads it */
  for(uint32_t at = 0; at < header; at += 97) {
    uint32_t n = header - at < 97 ? header - at : 97;
    ft_dng_stream_read_header(dng, at, file + at, n);
  }
  uint16_t* row = malloc((size_t)width * 3 * 2);
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t i = 0; i < width * 3; i++) {
      row[i] = (uint16_t)(y * 1000 + i);
    }
    ft_dng_stream_read_row(row, 0, file + header + (uint64_t)y * width * 6,
                           width * 6);
  }
  free(row);
  return file;
}

static uint32_t tag_value(const uint8_t* file, uint32_t tag) {
  uint32_t ifd = ft_read_little_endian32(file + 4);
  uint32_t n = ft_read_little_endian16(file + ifd);
  for(uint32_t i = 0; i < n; i++) {
    const uint8_t* e = file + ifd + 2 + 12 * i;
    if(ft_read_little_endian16(e) != tag) continue;
    return ft_read_little_endian16(e + 2) == 3 ? ft_read_little_endian16(e + 8)
                                               : ft_read_little_endian32(e + 8);
  }
  return 0xffffffffu;
}

static void check(uint32_t width, uint32_t height) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(width, height, &dng, &total);
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_parse_dng(file, total, &image, &e) == 0);
  CHECK(image.width == width && image.height == height);
  CHECK_NEAR(image.ppi, 6300, 1e-6);
  CHECK(strcmp(image.description, "holder=h1 film=bw ppi=6300 bin=1 frame=3") ==
        0);
  CHECK(strcmp(image.make, "Imacon") == 0);
  CHECK(strcmp(image.model, "Flextight Precision II") == 0);
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t i = 0; i < width * 3; i++) {
      float want = (float)(uint16_t)(y * 1000 + i) / 65535.0f;
      CHECK_NEAR(image.pixels[(size_t)y * width * 3 + i], want, 1e-7);
    }
  }
  CHECK(tag_value(file, 274) == 5);
  CHECK(tag_value(file, 262) == 34892);
  ft_free_image(&image);
  free(file);
}

/* the offset of tag's 12-byte IFD entry in file; 0 when it has none */
static size_t entry_of(const uint8_t* file, uint32_t tag) {
  uint32_t ifd = ft_read_little_endian32(file + 4);
  uint32_t n = ft_read_little_endian16(file + ifd);
  for(uint32_t i = 0; i < n; i++) {
    size_t at = ifd + 2 + 12 * i;
    if(ft_read_little_endian16(file + at) == tag) return at;
  }
  return 0;
}

/* a file whose h one-row strips all point at the same row: every strip
 * is valid alone, but w x h pixels cannot be in the file */
static uint8_t* overlap_file(uint32_t w, uint32_t h, size_t* n) {
  uint32_t entries = 11, ifd = 8, offsets = ifd + 2 + 12 * entries + 4;
  uint32_t lengths = offsets + 4 * h, bits = lengths + 4 * h, pixels = bits + 8;
  *n = pixels + (size_t)w * 6;
  uint8_t* b = calloc(*n, 1);
  CHECK(b != NULL);
  memcpy(b, "II*\0", 4);
  ft_write_little_endian32(b + 4, ifd);
  ft_write_little_endian16(b + ifd, (uint16_t)entries);
  static const uint32_t tags[11][3] = {{256, 4, 1}, {257, 4, 1},  {258, 3, 3},
                                       {259, 3, 1}, {262, 3, 1},  {273, 4, 0},
                                       {277, 3, 1}, {278, 4, 1},  {279, 4, 0},
                                       {284, 3, 1}, {50706, 1, 4}};
  uint32_t values[11] = {w, h, bits,    1, 34892,     offsets,
                         3, 1, lengths, 1, 0x00040101};
  for(uint32_t i = 0; i < entries; i++) {
    uint8_t* e = b + ifd + 2 + 12 * i;
    ft_write_little_endian16(e, (uint16_t)tags[i][0]);
    ft_write_little_endian16(e + 2, (uint16_t)tags[i][1]);
    /* the strip arrays: h values each */
    ft_write_little_endian32(e + 4, tags[i][2] == 0 ? h : tags[i][2]);
    ft_write_little_endian32(e + 8, values[i]);
  }
  for(uint32_t i = 0; i < 3; i++) {
    ft_write_little_endian16(b + bits + 2 * i, 16);
  }
  for(uint32_t i = 0; i < h; i++) {
    ft_write_little_endian32(b + offsets + 4 * i, pixels);
    ft_write_little_endian32(b + lengths + 4 * i, w * 6);
  }
  return b;
}

/* the reader's refusals, each with the reason and no image left */
static void check_refusals(void) {
  ft_dng_stream dng;
  uint64_t total;
  /* 300 x 400: rows of 1800 B, three strips */
  uint8_t* file = build(300, 400, &dng, &total);
  size_t n = (size_t)total;
  uint8_t* bad = malloc(n);
  CHECK(bad != NULL);
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_parse_dng(file, 7, &image, &e) == -1);
  CHECK(ft_parse_dng(file, n - 1, &image, &e) == -1); /* last strip short */
  CHECK(strstr(e.message, "strip") != NULL);
  CHECK(image.pixels == NULL);
  CHECK(ft_parse_dng(file, n / 2, &image, &e) == -1);
  memcpy(bad, file, n);
  bad[0] = 'M'; /* big-endian */
  CHECK(ft_parse_dng(bad, n, &image, &e) == -1);
  CHECK(strstr(e.message, "little-endian") != NULL);
  memcpy(bad, file, n);
  size_t at = entry_of(bad, 259);
  CHECK(at != 0);
  bad[at + 8] = 7; /* JPEG compressed */
  CHECK(ft_parse_dng(bad, n, &image, &e) == -1);
  CHECK(strstr(e.message, "compressed") != NULL);
  memcpy(bad, file, n);
  at = entry_of(bad, 262);
  bad[at + 8] = 0x23; /* 32803: CFA */
  bad[at + 9] = 0x80;
  CHECK(ft_parse_dng(bad, n, &image, &e) == -1);
  CHECK(strstr(e.message, "LinearRaw") != NULL);
  memcpy(bad, file, n);
  at = entry_of(bad, 50706);
  bad[at] = 0x13; /* tag 50707 -> 19 */
  bad[at + 1] = 0x00;
  CHECK(ft_parse_dng(bad, n, &image, &e) == -1);
  CHECK(strstr(e.message, "not a DNG") != NULL);
  /* random corruption of the header and IFD: no crash, no half-filled
   * image */
  srand(5);
  size_t header = entry_of(file, 50721) + 12;
  for(uint32_t i = 0; i < 3000; i++) {
    memcpy(bad, file, n);
    for(uint32_t j = 0; j < 1 + i % 4; j++) {
      bad[(size_t)rand() % header] = (uint8_t)rand();
    }
    ft_init_image(&image);
    if(ft_parse_dng(bad, n, &image, &e) == 0) {
      CHECK(image.pixels != NULL && image.width >= 1 && image.height >= 1);
      ft_free_image(&image);
    } else {
      CHECK(image.pixels == NULL);
    }
  }
  /* overlapping strips: w x h x 6 wraps a 32-bit size_t */
  {
    size_t length;
    uint8_t* overlap = overlap_file(34179, 41887, &length);
    ft_init_image(&image);
    CHECK(ft_parse_dng(overlap, length, &image, &e) == -1);
    CHECK(strstr(e.message, "do not fit") != NULL);
    CHECK(image.pixels == NULL);
    free(overlap);
  }
  /* IFD offset near 2^32: ifd + 2 wraps a 32-bit unsigned long */
  memcpy(bad, file, n);
  ft_write_little_endian32(bad + 4, 0xfffffffeu);
  ft_init_image(&image);
  CHECK(ft_parse_dng(bad, n, &image, &e) == -1);
  CHECK(image.pixels == NULL);
  /* the image the reader allocates: a size no platform holds in floats */
  CHECK(ft_allocate_image(&image, 2000000000, 2000000000, &e) == -1);
  CHECK(strstr(e.message, "too large") != NULL);
  CHECK(image.pixels == NULL);
  free(bad);
  free(file);
}

/* the header alone (ft_parse_dng_header): from the header's bytes only,
 * the size, the rows one run from data_offset (each row's samples where
 * ft_parse_dng reads them), the resolution, Orientation and description;
 * a header cut short, a file cut short and strips out of order refused,
 * with the reason */
static void check_header(uint32_t width, uint32_t height) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(width, height, &dng, &total);
  uint32_t head = ft_dng_stream_header_length(&dng);
  ft_dng_header header;
  ft_err e;
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(header.columns == width && header.rows == height);
  CHECK(header.row_bytes == width * 6);
  CHECK(header.data_offset == head);
  CHECK_NEAR(header.ppi, 6300, 1e-6);
  CHECK(header.orientation == FT_DNG_STREAM_SCAN_ORIENTATION);
  CHECK(strcmp(header.description,
               "holder=h1 film=bw ppi=6300 bin=1 frame=3") == 0);
  CHECK(!header.has_noise_profile);
  for(uint32_t y = 0; y < height; y++) {
    const uint8_t* row = file + header.data_offset + (size_t)y * width * 6;
    for(uint32_t i = 0; i < width * 3; i++) {
      CHECK(ft_read_little_endian16(row + 2 * i) == (uint16_t)(y * 1000 + i));
    }
  }
  /* the whole file given as the head: the same */
  ft_dng_header whole;
  CHECK(ft_parse_dng_header(file, total, total, &whole, &e) == 0);
  CHECK(memcmp(&whole, &header, sizeof header) == 0);
  /* the IFD past the bytes given: the header reaches further */
  CHECK(ft_parse_dng_header(file, 100, total, &header, &e) == -1);
  CHECK(strcmp(e.message, "dng: the header reaches past the first 100 bytes") ==
        0);
  /* the file cut short: its last strip outside */
  char want[48];
  CHECK(ft_parse_dng_header(file, head, total - 1, &header, &e) == -1);
  snprintf(want, sizeof want, "dng: strip %u outside the file",
           (unsigned)(dng.strip_count - 1));
  CHECK(strcmp(e.message, want) == 0);
  free(file);
}

/* a multi-strip file: its strip arrays past the IFD (a header one byte
 * short misses them), and two strips swapped (ft_parse_dng reads such a
 * file; the rows are no longer one run) */
static void check_header_strips(void) {
  ft_dng_stream dng;
  uint64_t total;
  /* rows of 120000 B: 2 per strip, 4 strips */
  uint8_t* file = build(20000, 7, &dng, &total);
  uint32_t head = ft_dng_stream_header_length(&dng);
  ft_dng_header header;
  ft_err e;
  char want[80];
  CHECK(ft_parse_dng_header(file, head - 1, total, &header, &e) == -1);
  snprintf(want, sizeof want, "dng: the header reaches past the first %u bytes",
           (unsigned)(head - 1));
  CHECK(strcmp(e.message, want) == 0);
  size_t at = entry_of(file, 273);
  CHECK(at != 0 && ft_read_little_endian32(file + at + 4) == 4);
  uint8_t* offsets = file + ft_read_little_endian32(file + at + 8);
  uint32_t second = ft_read_little_endian32(offsets + 4);
  ft_write_little_endian32(offsets + 4, ft_read_little_endian32(offsets + 8));
  ft_write_little_endian32(offsets + 8, second);
  ft_image image;
  ft_init_image(&image);
  CHECK(ft_parse_dng(file, (size_t)total, &image, &e) == 0);
  ft_free_image(&image);
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == -1);
  CHECK(strcmp(e.message,
               "dng: strip 1 not after strip 0 (the strips are "
               "not in one run)") == 0);
  /* more header than file */
  CHECK(ft_parse_dng_header(file, head, head - 1, &header, &e) == -1);
  free(file);
}

/* NoiseProfile (51041): six DOUBLEs written when given, read back
 * exactly by the header reader and ft_parse_dng; one pair stands for
 * every plane; a value no noise model has (S < 0, O <= 0) is none */
static void check_noise_profile(void) {
  const double profile[6] = {2.5e-5, 4e-9, 3.25e-5, 5e-9, 4.125e-5, 6e-9};
  ft_dng_stream_info info = {
    4, 3, 6300, "", "", FT_DNG_STREAM_SCAN_ORIENTATION, profile};
  ft_dng_stream dng;
  ft_dng_header header;
  ft_err e;
  CHECK(ft_dng_stream_init(&dng, &info, &e) == 0);
  uint32_t head = ft_dng_stream_header_length(&dng);
  uint64_t total = head + (uint64_t)dng.row_bytes * dng.height;
  uint8_t* file = calloc(1, (size_t)total);
  ft_dng_stream_read_header(&dng, 0, file, head);
  size_t at = entry_of(file, 51041);
  CHECK(at != 0 && ft_read_little_endian16(file + at + 2) == 12);
  CHECK(ft_read_little_endian32(file + at + 4) == 6);
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(header.has_noise_profile);
  CHECK(memcmp(header.noise_profile, profile, sizeof profile) == 0);
  ft_image image;
  ft_init_image(&image);
  CHECK(ft_parse_dng(file, (size_t)total, &image, &e) == 0);
  CHECK(image.has_noise_profile);
  CHECK(memcmp(image.noise_profile, profile, sizeof profile) == 0);
  ft_free_image(&image);
  /* one pair: every plane's */
  ft_write_little_endian32(file + at + 4, 2);
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(header.has_noise_profile);
  for(int i = 0; i < 6; i++) CHECK(header.noise_profile[i] == profile[i % 2]);
  /* a negative slope: none, the file still reads */
  ft_write_little_endian32(file + at + 4, 6);
  uint8_t* first = file + ft_read_little_endian32(file + at + 8);
  first[7] |= 0x80;
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(!header.has_noise_profile);
  free(file);
}

int main(void) {
  check_noise_profile();
  check(7, 5);
  /* rows of 120000 B: 2 per strip, 4 strips (arrays outside the IFD) */
  check(20000, 7);
  ft_dng_stream dng;
  ft_err reason;
  ft_dng_stream_info huge = {
    10000, 80000, 6300, "", "", FT_DNG_STREAM_SCAN_ORIENTATION, NULL};
  CHECK(ft_dng_stream_init(&dng, &huge, &reason) == -1);
  CHECK(strcmp(reason.message, "dng: 10000 x 80000 is over 4 GB") == 0);
  ft_dng_stream_info empty = {
    0, 5, 6300, "", "", FT_DNG_STREAM_SCAN_ORIENTATION, NULL};
  CHECK(ft_dng_stream_init(&dng, &empty, &reason) == -1);
  /* the Orientation is the caller's: 7 lands in tag 274; 0 and 9 are
   * refused */
  {
    ft_dng_stream turned;
    ft_dng_stream_info info = {4, 3, 6300, "", "", 7, NULL};
    CHECK(ft_dng_stream_init(&turned, &info, &reason) == 0);
    uint8_t* file = malloc(ft_dng_stream_header_length(&turned));
    ft_dng_stream_read_header(&turned, 0, file,
                              ft_dng_stream_header_length(&turned));
    CHECK(tag_value(file, 274) == 7);
    free(file);
    info.orientation = 0;
    CHECK(ft_dng_stream_init(&turned, &info, &reason) == -1);
    info.orientation = 9;
    CHECK(ft_dng_stream_init(&turned, &info, &reason) == -1);
  }
  check_refusals();
  check_header(7, 5);
  /* multi-strip: arrays outside the IFD */
  check_header(20000, 7);
  check_header_strips();
  return TEST_DONE();
}
