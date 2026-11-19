/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_dng_stream (moved from sancho/test/test_dng.c): a file built from
 * its header generator and rows parses with libft's ft_parse_dng (the reference
 * reader), pixels and tags equal; the tag set is ft_write_dng's (ftdev's DNG,
 * the brick test's) but Orientation 5 and Software; multi-strip arrays right;
 * over 4 GB refused. */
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
                             FT_DNG_STREAM_SCAN_ORIENTATION};
  ft_err reason;
  CHECK(ft_dng_stream_init(dng, &info, &reason) == 0);
  *total = ft_dng_stream_total_length(dng);
  uint8_t* file = malloc(*total);
  uint32_t header = ft_dng_stream_header_length(dng);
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

/* the IFD entry of tag in file, or NULL */
static const uint8_t* entry_of(const uint8_t* file, uint32_t tag) {
  uint32_t ifd = ft_read_little_endian32(file + 4);
  uint32_t n = ft_read_little_endian16(file + ifd);
  for(uint32_t i = 0; i < n; i++) {
    const uint8_t* e = file + ifd + 2 + 12 * i;
    if(ft_read_little_endian16(e) == tag) return e;
  }
  return NULL;
}

/* bytes of a field type's value */
static uint32_t type_bytes(uint32_t type) {
  switch(type) {
    case 3:
      return 2;
    case 4:
      return 4;
    case 5:
    case 10:
      return 8;
    default:
      return 1;
  }
}

/* the same tags as ft_write_dng writes for the same image, in the same
 * order and of the same type; the same counts and values but where
 * they must differ: StripOffsets (another layout), Orientation (5, gap
 * 12), Software (the writer's name), DateTime (now) */
static void check_tags_against_libft(uint32_t width, uint32_t height) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(width, height, &dng, &total);
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_allocate_image(&image, width, height, &e) == 0);
  image.ppi = 6300;
  snprintf(image.description, sizeof image.description, "%s",
           "holder=h1 film=bw ppi=6300 bin=1 frame=3");
  const char* path = "test/test_dng_ref.dng";
  CHECK(ft_write_dng(path, &image, &e) == 0);
  ft_free_image(&image);
  FILE* f = fopen(path, "rb");
  CHECK(f != NULL);
  uint8_t* ref = malloc((size_t)total + 4096);
  size_t ref_length = fread(ref, 1, (size_t)total + 4096, f);
  fclose(f);
  remove(path);
  uint32_t ifd = ft_read_little_endian32(ref + 4);
  uint32_t n = ft_read_little_endian16(ref + ifd);
  CHECK(n == ft_read_little_endian16(file + 8));
  for(uint32_t i = 0; i < n; i++) {
    const uint8_t* r = ref + ifd + 2 + 12 * i;
    uint32_t tag = ft_read_little_endian16(r);
    const uint8_t* g = file + 8 + 2 + 12 * i;
    CHECK(ft_read_little_endian16(g) == tag);
    CHECK(memcmp(g + 2, r + 2, 2) == 0);
    /* Software names its writer: "... sancho", not "... libft" */
    if(tag == 305) continue;
    CHECK(memcmp(g + 4, r + 4, 4) == 0);
    if(tag == 273 || tag == 274 || tag == 306) continue;
    uint32_t length = ft_read_little_endian32(r + 4) *
                      type_bytes(ft_read_little_endian16(r + 2));
    const uint8_t* rv =
      length <= 4 ? r + 8 : ref + ft_read_little_endian32(r + 8);
    const uint8_t* gv =
      length <= 4 ? g + 8 : file + ft_read_little_endian32(g + 8);
    CHECK(rv + length <= ref + ref_length);
    CHECK(memcmp(rv, gv, length) == 0);
  }
  CHECK(entry_of(file, 306) != NULL && entry_of(ref, 306) != NULL);
  free(ref);
  free(file);
}

int main(void) {
  check_tags_against_libft(7, 5);
  check_tags_against_libft(20000, 7);
  check(7, 5);
  /* rows of 120000 B: 2 per strip, 4 strips (arrays outside the IFD) */
  check(20000, 7);
  ft_dng_stream dng;
  ft_err reason;
  ft_dng_stream_info huge = {10000, 80000, 6300,
                             "",    "",    FT_DNG_STREAM_SCAN_ORIENTATION};
  CHECK(ft_dng_stream_init(&dng, &huge, &reason) == -1);
  CHECK(strcmp(reason.message, "dng: 10000 x 80000 is over 4 GB") == 0);
  ft_dng_stream_info empty = {0,  5,  6300,
                              "", "", FT_DNG_STREAM_SCAN_ORIENTATION};
  CHECK(ft_dng_stream_init(&dng, &empty, &reason) == -1);
  /* the Orientation is the caller's: 7 lands in tag 274; 0 and 9 are
   * refused */
  {
    ft_dng_stream turned;
    ft_dng_stream_info info = {4, 3, 6300, "", "", 7};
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
  return TEST_DONE();
}
