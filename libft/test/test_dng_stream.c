/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_dng.h"
#include "ft_dng_stream.h"
#include "ft_endian.h"
#include "ft_image.h"
#include "test/ftest.h"

#define ODD_HEADER_CHUNK_BYTES 97
#define DESCRIPTION "holder=h1 film=bw ppi=6300 bin=1 frame=3"
#define TAG_IMAGE_DESCRIPTION 270
#define TAG_STRIP_OFFSETS 273
#define TAG_ORIENTATION 274
#define TAG_X_RESOLUTION 282
#define TAG_Y_RESOLUTION 283
#define TAG_PLANAR_CONFIGURATION 284
#define TAG_DNG_VERSION 50706
#define TAG_COLOR_MATRIX1 50721
#define TAG_NOISE_PROFILE 51041
#define TAG_UNKNOWN_TO_THE_READER 19
#define TAG_PHOTOMETRIC 262
#define TAG_COMPRESSION 259
#define PHOTOMETRIC_LINEAR_RAW 34892
#define PHOTOMETRIC_CFA 32803
#define COMPRESSION_JPEG 7
#define TIFF_SHORT 3
#define TIFF_DOUBLE 12
#define IFD_ENTRY_BYTES 12
#define BIG_ENDIAN_BYTE_ORDER_MARK 'M'
#define KIB 1024

static uint8_t* build(uint32_t width, uint32_t height, ft_dng_stream* dng,
                      uint64_t* total) {
  ft_dng_stream_info info = {width,
                             height,
                             6300,
                             DESCRIPTION,
                             "2026:11:15 10:00:00",
                             FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
                             NULL};
  ft_err reason;
  CHECK(ft_dng_stream_init(dng, &info, &reason) == 0);
  uint32_t header = ft_dng_stream_header_length(dng);
  *total = header + (uint64_t)dng->row_bytes * dng->height;
  uint8_t* file = malloc(*total);
  for(uint32_t at = 0; at < header; at += ODD_HEADER_CHUNK_BYTES) {
    uint32_t n = header - at < ODD_HEADER_CHUNK_BYTES ? header - at
                                                      : ODD_HEADER_CHUNK_BYTES;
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

static uint8_t* build_header_only(const ft_dng_stream_info* info,
                                  ft_dng_stream* dng) {
  ft_err reason;
  CHECK(ft_dng_stream_init(dng, info, &reason) == 0);
  uint32_t header = ft_dng_stream_header_length(dng);
  uint8_t* file = malloc(header);
  ft_dng_stream_read_header(dng, 0, file, header);
  return file;
}

static uint32_t tag_value(const uint8_t* file, uint32_t tag) {
  uint32_t ifd = ft_read_little_endian32(file + 4);
  uint32_t n = ft_read_little_endian16(file + ifd);
  for(uint32_t i = 0; i < n; i++) {
    const uint8_t* e = file + ifd + 2 + IFD_ENTRY_BYTES * i;
    if(ft_read_little_endian16(e) != tag) continue;
    return ft_read_little_endian16(e + 2) == TIFF_SHORT
             ? ft_read_little_endian16(e + 8)
             : ft_read_little_endian32(e + 8);
  }
  return 0xffffffffu;
}

static size_t find_entry_offset_or_0(const uint8_t* file, uint32_t tag) {
  uint32_t ifd = ft_read_little_endian32(file + 4);
  uint32_t n = ft_read_little_endian16(file + ifd);
  for(uint32_t i = 0; i < n; i++) {
    size_t at = ifd + 2 + IFD_ENTRY_BYTES * i;
    if(ft_read_little_endian16(file + at) == tag) return at;
  }
  return 0;
}

static void rename_tag(uint8_t* file, uint32_t tag, uint16_t new_tag) {
  size_t at = find_entry_offset_or_0(file, tag);
  CHECK(at != 0);
  ft_write_little_endian16(file + at, new_tag);
}

static void test_written_file_reads_back_pixels_and_tags(uint32_t width,
                                                         uint32_t height) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(width, height, &dng, &total);
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_parse_dng(file, total, &image, &e) == 0);
  CHECK(image.width == width && image.height == height);
  CHECK_NEAR(image.output_ppi_or_0, 6300, 1e-6);
  CHECK(strcmp(image.description, DESCRIPTION) == 0);
  CHECK(strcmp(image.make, "Imacon") == 0);
  CHECK(strcmp(image.model, "Flextight Precision II") == 0);
  for(uint32_t y = 0; y < height; y++) {
    for(uint32_t i = 0; i < width * 3; i++) {
      float want = (float)(uint16_t)(y * 1000 + i) / 65535.0f;
      CHECK_NEAR(image.pixels[(size_t)y * width * 3 + i], want, 1e-7);
    }
  }
  CHECK(tag_value(file, TAG_ORIENTATION) == 5);
  CHECK(tag_value(file, TAG_PHOTOMETRIC) == PHOTOMETRIC_LINEAR_RAW);
  ft_free_image(&image);
  free(file);
}

static void test_quantise_clamps_and_rounds_to_nearest(void) {
  CHECK(ft_quantise_dng_sample(-1.0f) == 0);
  CHECK(ft_quantise_dng_sample(0.0f) == 0);
  CHECK(ft_quantise_dng_sample(2.0f) == 65535);
  CHECK(ft_quantise_dng_sample(1.0f) == 65535);
  CHECK(ft_quantise_dng_sample(0.5f) == 32768);
  CHECK(ft_quantise_dng_sample(1.0f / 65535.0f * 0.49f) == 0);
  CHECK(ft_quantise_dng_sample(1.0f / 65535.0f * 0.51f) == 1);
}

static void test_colour_matrix_reads_back_as_ft_images_srgb_from_xyz(void) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(7, 5, &dng, &total);
  ft_image fresh;
  ft_init_image(&fresh);
  ft_image image;
  ft_init_image(&image);
  memset(image.xyz_to_rgb, 0, sizeof image.xyz_to_rgb);
  ft_err e;
  CHECK(ft_parse_dng(file, total, &image, &e) == 0);
  for(uint32_t i = 0; i < 9; i++) {
    CHECK_NEAR(image.xyz_to_rgb[i], fresh.xyz_to_rgb[i], 1e-7);
  }
  CHECK(find_entry_offset_or_0(file, TAG_COLOR_MATRIX1) != 0);
  ft_free_image(&image);
  free(file);
}

static void test_ppi_lands_in_x_and_y_resolution(void) {
  ft_dng_stream_info info = {
    4, 3, 6300, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, NULL};
  ft_dng_stream dng;
  uint8_t* file = build_header_only(&info, &dng);
  uint32_t x_at = tag_value(file, TAG_X_RESOLUTION);
  uint32_t y_at = tag_value(file, TAG_Y_RESOLUTION);
  CHECK(ft_read_little_endian32(file + x_at) == 6300000);
  CHECK(ft_read_little_endian32(file + x_at + 4) == 1000);
  CHECK(memcmp(file + x_at, file + y_at, 8) == 0);
  free(file);
}

static void test_a_fractional_ppi_lands_to_the_nearest_thousandth(void) {
  ft_dng_stream_info info = {
    4,   3, 266.6667, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
    NULL};
  ft_dng_stream dng;
  uint8_t* file = build_header_only(&info, &dng);
  uint32_t x_at = tag_value(file, TAG_X_RESOLUTION);
  CHECK(ft_read_little_endian32(file + x_at) == 266667);
  CHECK(ft_read_little_endian32(file + x_at + 4) == 1000);
  free(file);
}

static void test_ppi_too_large_for_thousandths_lands_whole(void) {
  ft_dng_stream_info info = {
    4, 3, 5000000, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, NULL};
  ft_dng_stream dng;
  uint8_t* file = build_header_only(&info, &dng);
  uint32_t x_at = tag_value(file, TAG_X_RESOLUTION);
  uint32_t y_at = tag_value(file, TAG_Y_RESOLUTION);
  CHECK(ft_read_little_endian32(file + x_at) == 5000000);
  CHECK(ft_read_little_endian32(file + x_at + 4) == 1);
  CHECK(memcmp(file + x_at, file + y_at, 8) == 0);
  free(file);
}

static void test_tags_are_written_in_ascending_order(void) {
  const double profile[6] = {1e-5, 1e-9, 1e-5, 1e-9, 1e-5, 1e-9};
  ft_dng_stream_info info = {4,
                             3,
                             6300,
                             DESCRIPTION,
                             "2026:11:15 10:00:00",
                             FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
                             profile};
  ft_dng_stream dng;
  uint8_t* file = build_header_only(&info, &dng);
  uint32_t ifd = ft_read_little_endian32(file + 4);
  uint32_t n = ft_read_little_endian16(file + ifd);
  CHECK(n == 28);
  for(uint32_t i = 1; i < n; i++) {
    const uint8_t* entry = file + ifd + 2 + IFD_ENTRY_BYTES * i;
    CHECK(ft_read_little_endian16(entry - IFD_ENTRY_BYTES) <
          ft_read_little_endian16(entry));
  }
  free(file);
}

static void test_empty_description_and_date_write_no_tag(void) {
  ft_dng_stream_info info = {
    4, 3, 6300, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, NULL};
  ft_dng_stream dng;
  uint8_t* file = build_header_only(&info, &dng);
  uint32_t ifd = ft_read_little_endian32(file + 4);
  CHECK(ft_read_little_endian16(file + ifd) == 25);
  CHECK(find_entry_offset_or_0(file, TAG_IMAGE_DESCRIPTION) == 0);
  free(file);
}

static void test_description_limit_includes_the_nul(void) {
  char description[FT_DNG_STREAM_DESCRIPTION_MAX + 1];
  memset(description, 'x', sizeof description);
  description[FT_DNG_STREAM_DESCRIPTION_MAX - 1] = '\0';
  ft_dng_stream_info info = {
    4,           3,  6300,
    description, "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
    NULL};
  ft_dng_stream dng;
  ft_err e;
  CHECK(ft_dng_stream_init(&dng, &info, &e) == 0);
  description[FT_DNG_STREAM_DESCRIPTION_MAX - 1] = 'x';
  description[FT_DNG_STREAM_DESCRIPTION_MAX] = '\0';
  CHECK(ft_dng_stream_init(&dng, &info, &e) == -1);
  CHECK(strcmp(e.message, "dng: description too long") == 0);
}

static void test_reader_keeps_the_longest_description_the_writer_writes(void) {
  CHECK(FT_DNG_DESCRIPTION_BYTES == FT_DNG_STREAM_DESCRIPTION_MAX);
  char description[FT_DNG_STREAM_DESCRIPTION_MAX];
  memset(description, 'y', sizeof description);
  description[sizeof description - 1] = '\0';
  ft_dng_stream_info info = {
    4,           3,  6300,
    description, "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
    NULL};
  ft_dng_stream dng;
  uint8_t* head = build_header_only(&info, &dng);
  uint32_t length = ft_dng_stream_header_length(&dng);
  ft_dng_header header;
  ft_err e;
  CHECK(ft_parse_dng_header(head, length, length + (uint64_t)dng.row_bytes * 3,
                            &header, &e) == 0);
  CHECK(strcmp(header.description, description) == 0);
  free(head);
}

static void test_header_is_under_fixed_max_plus_8_bytes_per_strip(void) {
  ft_dng_stream dng;
  ft_err e;
  ft_dng_stream_info widest_2_gb = {
    43690, 2000000000u / (43690u * 6u),
    6300,  "",
    "",    FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
    NULL};
  CHECK(ft_dng_stream_init(&dng, &widest_2_gb, &e) == 0);
  CHECK(ft_dng_stream_header_length(&dng) <=
        FT_DNG_STREAM_FIXED_MAX + 8 * dng.strip_count);
  CHECK(ft_dng_stream_header_length(&dng) < 256 * KIB);
}

static void test_too_large_empty_or_badly_oriented_info_is_refused(void) {
  ft_dng_stream dng;
  ft_err reason;
  ft_dng_stream_info huge = {
    10000, 80000, 6300, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES,
    NULL};
  CHECK(ft_dng_stream_init(&dng, &huge, &reason) == -1);
  CHECK(strcmp(reason.message, "dng: 10000 x 80000 is over 4 GB") == 0);
  ft_dng_stream_info empty = {
    0, 5, 6300, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, NULL};
  CHECK(ft_dng_stream_init(&dng, &empty, &reason) == -1);
}

static void test_orientation_is_the_callers_from_1_to_8(void) {
  ft_dng_stream turned;
  ft_err reason;
  ft_dng_stream_info info = {4, 3, 6300, "", "", 7, NULL};
  uint8_t* file = build_header_only(&info, &turned);
  CHECK(tag_value(file, TAG_ORIENTATION) == 7);
  free(file);
  info.orientation = 0;
  CHECK(ft_dng_stream_init(&turned, &info, &reason) == -1);
  info.orientation = 9;
  CHECK(ft_dng_stream_init(&turned, &info, &reason) == -1);
}

static uint8_t* build_overlapping_strips_file(uint32_t w, uint32_t h,
                                              size_t* n) {
  uint32_t entries = 11, ifd = 8, offsets = ifd + 2 + 12 * entries + 4;
  uint32_t lengths = offsets + 4 * h, bits = lengths + 4 * h, pixels = bits + 8;
  *n = pixels + (size_t)w * 6;
  uint8_t* b = calloc(*n, 1);
  CHECK(b != NULL);
  memcpy(b, "II*\0", 4);
  ft_write_little_endian32(b + 4, ifd);
  ft_write_little_endian16(b + ifd, (uint16_t)entries);
  const uint32_t strip_array = 0;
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
    ft_write_little_endian32(e + 4, tags[i][2] == strip_array ? h : tags[i][2]);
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

static void expect_refused(const uint8_t* file, size_t n, const char* reason) {
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_parse_dng(file, n, &image, &e) == -1);
  if(reason != NULL) CHECK(strstr(e.message, reason) != NULL);
  CHECK(image.pixels == NULL);
}

static void test_reader_refuses_with_the_reason_and_no_image(void) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(300, 400, &dng, &total);
  CHECK(dng.strip_count == 3);
  size_t n = (size_t)total;
  uint8_t* bad = malloc(n);
  CHECK(bad != NULL);
  expect_refused(file, 7, NULL);
  size_t last_strip_one_byte_short = n - 1;
  expect_refused(file, last_strip_one_byte_short, "strip");
  expect_refused(file, n / 2, NULL);
  memcpy(bad, file, n);
  bad[0] = BIG_ENDIAN_BYTE_ORDER_MARK;
  expect_refused(bad, n, "little-endian");
  memcpy(bad, file, n);
  size_t at = find_entry_offset_or_0(bad, TAG_COMPRESSION);
  CHECK(at != 0);
  bad[at + 8] = COMPRESSION_JPEG;
  expect_refused(bad, n, "compressed");
  memcpy(bad, file, n);
  at = find_entry_offset_or_0(bad, TAG_PHOTOMETRIC);
  ft_write_little_endian16(bad + at + 8, PHOTOMETRIC_CFA);
  expect_refused(bad, n, "LinearRaw");
  memcpy(bad, file, n);
  rename_tag(bad, TAG_DNG_VERSION, TAG_UNKNOWN_TO_THE_READER);
  expect_refused(bad, n, "not a DNG");
  free(bad);
  free(file);
}

static void test_random_header_corruption_never_crashes_or_half_fills(
  uint32_t width, uint32_t height, uint32_t corrupt_files) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(width, height, &dng, &total);
  size_t n = (size_t)total;
  uint8_t* bad = malloc(n);
  CHECK(bad != NULL);
  ft_image image;
  ft_err e;
  srand(5);
  size_t header_and_ifd =
    find_entry_offset_or_0(file, TAG_COLOR_MATRIX1) + IFD_ENTRY_BYTES;
  for(uint32_t i = 0; i < corrupt_files; i++) {
    memcpy(bad, file, n);
    for(uint32_t j = 0; j < 1 + i % 4; j++) {
      bad[(size_t)rand() % header_and_ifd] = (uint8_t)rand();
    }
    ft_init_image(&image);
    if(ft_parse_dng(bad, n, &image, &e) == 0) {
      CHECK(image.pixels != NULL && image.width >= 1 && image.height >= 1);
      ft_free_image(&image);
    } else {
      CHECK(image.pixels == NULL);
    }
  }
  free(bad);
  free(file);
}

static void test_overlapping_strips_whose_size_wraps_32_bits_are_refused(void) {
  size_t length;
  uint8_t* overlap = build_overlapping_strips_file(34179, 41887, &length);
  expect_refused(overlap, length, "do not fit");
  free(overlap);
}

static void test_ifd_offset_near_2_to_the_32_is_refused(void) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(300, 400, &dng, &total);
  ft_write_little_endian32(file + 4, 0xfffffffeu);
  expect_refused(file, (size_t)total, NULL);
  free(file);
}

static void test_image_too_large_for_floats_is_not_allocated(void) {
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_allocate_image(&image, 2000000000, 2000000000, &e) == -1);
  CHECK(strstr(e.message, "too large") != NULL);
  CHECK(image.pixels == NULL);
}

static void test_missing_planar_configuration_reads_as_chunky(void) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(7, 5, &dng, &total);
  rename_tag(file, TAG_PLANAR_CONFIGURATION, TAG_PLANAR_CONFIGURATION + 1);
  ft_image image;
  ft_init_image(&image);
  ft_err e;
  CHECK(ft_parse_dng(file, (size_t)total, &image, &e) == 0);
  ft_free_image(&image);
  free(file);
}

static void test_header_alone_gives_the_layout_from_its_bytes(uint32_t width,
                                                              uint32_t height) {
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
  CHECK(header.orientation == FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES);
  CHECK(strcmp(header.description, DESCRIPTION) == 0);
  CHECK(!header.has_noise_profile);
  for(uint32_t y = 0; y < height; y++) {
    const uint8_t* row = file + header.data_offset + (size_t)y * width * 6;
    for(uint32_t i = 0; i < width * 3; i++) {
      CHECK(ft_read_little_endian16(row + 2 * i) == (uint16_t)(y * 1000 + i));
    }
  }
  ft_dng_header whole_file_as_head;
  CHECK(ft_parse_dng_header(file, total, total, &whole_file_as_head, &e) == 0);
  CHECK(memcmp(&whole_file_as_head, &header, sizeof header) == 0);
  CHECK(ft_parse_dng_header(file, 100, total, &header, &e) == -1);
  CHECK(strcmp(e.message, "dng: the header reaches past the first 100 bytes") ==
        0);
  char want[48];
  uint64_t last_strip_one_byte_short = total - 1;
  CHECK(ft_parse_dng_header(file, head, last_strip_one_byte_short, &header,
                            &e) == -1);
  snprintf(want, sizeof want, "dng: strip %u outside the file",
           (unsigned)(dng.strip_count - 1));
  CHECK(strcmp(e.message, want) == 0);
  free(file);
}

static void test_header_without_resolution_orientation_or_description(void) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(7, 5, &dng, &total);
  uint32_t head = ft_dng_stream_header_length(&dng);
  rename_tag(file, TAG_X_RESOLUTION, TAG_X_RESOLUTION - 1);
  rename_tag(file, TAG_ORIENTATION, TAG_ORIENTATION + 1);
  rename_tag(file, TAG_IMAGE_DESCRIPTION, TAG_IMAGE_DESCRIPTION - 1);
  ft_dng_header header;
  ft_err e;
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(header.ppi == 0);
  CHECK(header.orientation == 1);
  CHECK(header.description[0] == '\0');
  free(file);
}

static void test_header_needs_its_strip_arrays_and_strips_in_one_run(void) {
  ft_dng_stream dng;
  uint64_t total;
  uint8_t* file = build(20000, 7, &dng, &total);
  CHECK(dng.rows_per_strip == 2 && dng.strip_count == 4);
  uint32_t head = ft_dng_stream_header_length(&dng);
  ft_dng_header header;
  ft_err e;
  char want[80];
  CHECK(ft_parse_dng_header(file, head - 1, total, &header, &e) == -1);
  snprintf(want, sizeof want, "dng: the header reaches past the first %u bytes",
           (unsigned)(head - 1));
  CHECK(strcmp(e.message, want) == 0);
  size_t at = find_entry_offset_or_0(file, TAG_STRIP_OFFSETS);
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
  uint64_t shorter_than_the_header = head - 1;
  CHECK(ft_parse_dng_header(file, head, shorter_than_the_header, &header, &e) ==
        -1);
  free(file);
}

static void test_noise_profile_reads_back_exactly_one_pair_for_all_planes(
  void) {
  const double profile[6] = {2.5e-5, 4e-9, 3.25e-5, 5e-9, 4.125e-5, 6e-9};
  ft_dng_stream_info info = {
    4, 3, 6300, "", "", FT_DNG_STREAM_ORIENTATION_ROWS_ARE_SCAN_LINES, profile};
  ft_dng_stream dng;
  ft_dng_header header;
  ft_err e;
  CHECK(ft_dng_stream_init(&dng, &info, &e) == 0);
  uint32_t head = ft_dng_stream_header_length(&dng);
  uint64_t total = head + (uint64_t)dng.row_bytes * dng.height;
  uint8_t* file = calloc(1, (size_t)total);
  ft_dng_stream_read_header(&dng, 0, file, head);
  size_t at = find_entry_offset_or_0(file, TAG_NOISE_PROFILE);
  CHECK(at != 0 && ft_read_little_endian16(file + at + 2) == TIFF_DOUBLE);
  CHECK(ft_read_little_endian32(file + at + 4) == 6);
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(header.has_noise_profile);
  CHECK(memcmp(header.noise_profile_slope_offset_rgb, profile,
               sizeof profile) == 0);
  ft_image image;
  ft_init_image(&image);
  CHECK(ft_parse_dng(file, (size_t)total, &image, &e) == 0);
  CHECK(image.has_noise_profile);
  CHECK(memcmp(image.noise_profile, profile, sizeof profile) == 0);
  ft_free_image(&image);
  uint32_t one_pair = 2;
  ft_write_little_endian32(file + at + 4, one_pair);
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(header.has_noise_profile);
  for(int i = 0; i < 6; i++)
    CHECK(header.noise_profile_slope_offset_rgb[i] == profile[i % 2]);
  ft_write_little_endian32(file + at + 4, 6);
  uint8_t* first_slope = file + ft_read_little_endian32(file + at + 8);
  uint8_t double_sign_bit = 0x80;
  first_slope[7] |= double_sign_bit;
  CHECK(ft_parse_dng_header(file, head, total, &header, &e) == 0);
  CHECK(!header.has_noise_profile);
  free(file);
}

int main(void) {
  test_noise_profile_reads_back_exactly_one_pair_for_all_planes();
  test_written_file_reads_back_pixels_and_tags(7, 5);
  test_written_file_reads_back_pixels_and_tags(20000, 7);
  test_too_large_empty_or_badly_oriented_info_is_refused();
  test_orientation_is_the_callers_from_1_to_8();
  test_reader_refuses_with_the_reason_and_no_image();
  const uint32_t one_strip_w = 7, one_strip_h = 5;
  const uint32_t three_strips_w = 300, three_strips_h = 400;
  test_random_header_corruption_never_crashes_or_half_fills(one_strip_w,
                                                            one_strip_h, 3000);
  test_random_header_corruption_never_crashes_or_half_fills(
    three_strips_w, three_strips_h, 200);
  test_overlapping_strips_whose_size_wraps_32_bits_are_refused();
  test_ifd_offset_near_2_to_the_32_is_refused();
  test_image_too_large_for_floats_is_not_allocated();
  test_header_alone_gives_the_layout_from_its_bytes(7, 5);
  test_header_alone_gives_the_layout_from_its_bytes(20000, 7);
  test_header_needs_its_strip_arrays_and_strips_in_one_run();
  test_quantise_clamps_and_rounds_to_nearest();
  test_colour_matrix_reads_back_as_ft_images_srgb_from_xyz();
  test_ppi_lands_in_x_and_y_resolution();
  test_a_fractional_ppi_lands_to_the_nearest_thousandth();
  test_ppi_too_large_for_thousandths_lands_whole();
  test_tags_are_written_in_ascending_order();
  test_empty_description_and_date_write_no_tag();
  test_description_limit_includes_the_nul();
  test_reader_keeps_the_longest_description_the_writer_writes();
  test_header_is_under_fixed_max_plus_8_bytes_per_strip();
  test_missing_planar_configuration_reads_as_chunky();
  test_header_without_resolution_orientation_or_description();
  return TEST_DONE();
}
