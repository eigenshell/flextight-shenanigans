/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_icc.h"
#include "ft_jpeg.h"
#include "test/ftest.h"

#define OUTPUT_BUFFER_BYTES 4096

typedef struct {
  unsigned char* bytes;
  size_t n, cap;
  size_t pieces, largest;
  size_t fail_at_piece_or_0;
} sink_buf;

typedef enum {
  PUSH_ALL_AT_ONCE,
  PUSH_ONE_ROW_A_CALL,
  PUSH_RANDOM_CHUNKS_1_TO_20
} push_pattern;

static int32_t collect(void* context, const uint8_t* bytes, size_t length) {
  sink_buf* s = context;
  s->pieces++;
  if(length > s->largest) s->largest = length;
  if(s->fail_at_piece_or_0 && s->pieces == s->fail_at_piece_or_0) return -1;
  if(s->n + length > s->cap) {
    size_t cap = s->cap ? s->cap : 1024;
    while(cap < s->n + length) cap *= 2;
    s->bytes = realloc(s->bytes, cap);
    CHECK(s->bytes != NULL);
    s->cap = cap;
  }
  memcpy(s->bytes + s->n, bytes, length);
  s->n += length;
  return 0;
}

static unsigned long lcg = 777;
static int rnd(int n) {
  lcg = lcg * 1103515245UL + 12345UL;
  return (int)((lcg >> 16) % (unsigned long)n);
}

static void fill(unsigned char* rgb, int w, int h, int kind) {
  int i, n = w * h * 3;
  for(i = 0; i < n; i++) {
    int x = (i / 3) % w, y = (i / 3) / w, c = i % 3;
    if(kind == 0)
      rgb[i] = (unsigned char)((x * (c + 1) * 5 + y * 7) & 255);
    else
      rgb[i] = (unsigned char)rnd(256);
  }
}

static void stream(const unsigned char* rgb, int w, int h,
                   const ft_jpeg_settings* s, push_pattern pushes,
                   sink_buf* out) {
  ft_jpeg_stream* js;
  ft_err e;
  int y = 0;
  memset(out, 0, sizeof *out);
  CHECK(ft_begin_jpeg_stream(w, h, s, collect, out, &js, &e) == 0);
  while(y < h) {
    int k = pushes == PUSH_ONE_ROW_A_CALL          ? 1
            : pushes == PUSH_RANDOM_CHUNKS_1_TO_20 ? 1 + rnd(20)
                                                   : h;
    if(k > h - y) k = h - y;
    CHECK(ft_push_jpeg_rows(js, rgb + (size_t)y * w * 3, k, &e) == 0);
    y += k;
  }
  CHECK(ft_end_jpeg_stream(js, &e) == 0);
  ft_free_jpeg_stream(js);
}

static uint32_t be16(const unsigned char* p) { return (p[0] << 8) | p[1]; }

static uint32_t read_exif_orientation_or_0(const unsigned char* b, size_t n) {
  size_t i = 2;
  CHECK(n > 4 && b[0] == 0xFF && b[1] == 0xD8);
  while(i + 4 <= n && b[i] == 0xFF && b[i + 1] != 0xDA) {
    uint32_t len = be16(b + i + 2);
    const unsigned char* d = b + i + 4;
    if(b[i + 1] == 0xE1 && len >= 8 && memcmp(d, "Exif\0\0", 6) == 0) {
      const unsigned char* t = d + 6;
      int big = t[0] == 'M';
#define U16(p) \
  (big ? (uint32_t)((p)[0] << 8 | (p)[1]) : (uint32_t)((p)[1] << 8 | (p)[0]))
#define U32(p) \
  (big ? (U16(p) << 16 | U16((p) + 2)) : (U16((p) + 2) << 16 | U16(p)))
      uint32_t ifd = U32(t + 4), count, k;
      CHECK(U16(t + 2) == 42);
      count = U16(t + ifd);
      for(k = 0; k < count; k++) {
        const unsigned char* en = t + ifd + 2 + 12 * k;
        if(U16(en) == 0x0112) {
          CHECK(U16(en + 2) == 3 && U32(en + 4) == 1);
          return U16(en + 8);
        }
      }
      return 0;
    }
    i += 2 + len;
  }
  return 0;
}

static void test_same_bytes_however_the_rows_are_pushed(unsigned char* rgb) {
  static const int SZ[][2] = {{1, 1},   {8, 8},   {7, 9},   {17, 33},
                              {64, 48}, {33, 16}, {16, 17}, {257, 131}};
  static const int Q[] = {1, 50, 90, 100};
  unsigned char icc[FT_ICC_MAX_BYTES];
  size_t icc_n = ft_build_icc_profile(FT_SPACE_SRGB, icc, sizeof icc);
  CHECK(icc_n > 0);
  ft_jpeg_settings set;
  sink_buf out;
  for(size_t s = 0; s < sizeof SZ / sizeof SZ[0]; s++)
    for(int kind = 0; kind < 2; kind++)
      for(size_t q = 0; q < sizeof Q / sizeof Q[0]; q++)
        for(int pushes = PUSH_ALL_AT_ONCE; pushes <= PUSH_RANDOM_CHUNKS_1_TO_20;
            pushes++) {
          int w = SZ[s][0], h = SZ[s][1];
          sink_buf all_at_once;
          fill(rgb, w, h, kind);
          ft_init_jpeg_settings(&set);
          set.quality = Q[q];
          set.orientation = (uint32_t)(1 + (s + q) % 8);
          set.ppi = 1411.2;
          set.icc_profile = icc;
          set.icc_profile_length = icc_n;
          set.comment = "emulsion=portra400\n";
          stream(rgb, w, h, &set, PUSH_ALL_AT_ONCE, &all_at_once);
          stream(rgb, w, h, &set, (push_pattern)pushes, &out);
          if(out.n != all_at_once.n ||
             memcmp(out.bytes, all_at_once.bytes, all_at_once.n) != 0) {
            fprintf(stderr, "%dx%d q%d kind %d pushes %d: differ\n", w, h, Q[q],
                    kind, pushes);
            CHECK(0);
          }
          CHECK(read_exif_orientation_or_0(out.bytes, out.n) ==
                set.orientation);
          free(all_at_once.bytes);
          free(out.bytes);
        }
}

static void test_every_orientation_reads_back_and_0_writes_no_exif(
  unsigned char* rgb) {
  ft_jpeg_settings set;
  sink_buf out;
  fill(rgb, 40, 24, 0);
  for(uint32_t o = 0; o <= 8; o++) {
    ft_init_jpeg_settings(&set);
    set.orientation = o;
    stream(rgb, 40, 24, &set, PUSH_RANDOM_CHUNKS_1_TO_20, &out);
    CHECK(read_exif_orientation_or_0(out.bytes, out.n) == o);
    free(out.bytes);
  }
}

static void test_sink_gets_a_big_image_in_pieces_of_at_most_4_kib(
  unsigned char* rgb) {
  ft_jpeg_settings set;
  sink_buf out;
  fill(rgb, 257, 131, 1);
  ft_init_jpeg_settings(&set);
  stream(rgb, 257, 131, &set, PUSH_ONE_ROW_A_CALL, &out);
  CHECK(out.n > 16 * OUTPUT_BUFFER_BYTES &&
        out.pieces >= out.n / OUTPUT_BUFFER_BYTES &&
        out.largest <= OUTPUT_BUFFER_BYTES);
  free(out.bytes);
}

static void test_bad_orientation_size_quality_and_row_counts_are_refused(
  unsigned char* rgb) {
  ft_jpeg_settings set;
  ft_jpeg_stream* js;
  sink_buf out;
  ft_err e;
  ft_init_jpeg_settings(&set);
  set.orientation = 9;
  CHECK(ft_begin_jpeg_stream(8, 8, &set, collect, &out, &js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: orientation 9 (0, 1..8)") == 0 && js == NULL);
  set.orientation = 1;
  CHECK(ft_begin_jpeg_stream(0, 5, &set, collect, &out, &js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: bad size 0x5") == 0);
  set.quality = 101;
  CHECK(ft_begin_jpeg_stream(5, 5, &set, collect, &out, &js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: quality 101 (1..100)") == 0);
  set.quality = FT_JPEG_EXPORT_QUALITY;
  memset(&out, 0, sizeof out);
  CHECK(ft_begin_jpeg_stream(8, 10, &set, collect, &out, &js, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb, 9, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb, 2, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: 11 rows past the image's 10") == 0);
  CHECK(ft_end_jpeg_stream(js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: 9 of 10 rows") == 0);
  ft_free_jpeg_stream(js);
  free(out.bytes);
}

static void test_failing_sink_fails_the_stream_for_good(unsigned char* rgb) {
  ft_jpeg_settings set;
  ft_jpeg_stream* js;
  sink_buf out;
  ft_err e;
  ft_init_jpeg_settings(&set);
  memset(&out, 0, sizeof out);
  set.orientation = 1;
  out.fail_at_piece_or_0 = 2;
  CHECK(ft_begin_jpeg_stream(64, 160, &set, collect, &out, &js, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb, 160, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: the sink failed") == 0);
  CHECK(ft_end_jpeg_stream(js, &e) == -1);
  ft_free_jpeg_stream(js);
  free(out.bytes);
}

static void test_comment_of_max_bytes_fits_one_marker_one_more_refused(void) {
  char* comment = malloc(FT_JPEG_COMMENT_MAX_BYTES + 2);
  CHECK(comment != NULL);
  memset(comment, 'c', FT_JPEG_COMMENT_MAX_BYTES + 1);
  comment[FT_JPEG_COMMENT_MAX_BYTES] = '\0';
  ft_jpeg_settings set;
  ft_jpeg_stream* js;
  sink_buf out;
  ft_err e;
  ft_init_jpeg_settings(&set);
  set.comment = comment;
  memset(&out, 0, sizeof out);
  CHECK(ft_begin_jpeg_stream(8, 8, &set, collect, &out, &js, &e) == 0);
  ft_free_jpeg_stream(js);
  const unsigned char* com = NULL;
  for(size_t i = 0; i + 4 <= out.n; i++) {
    if(out.bytes[i] == 0xFF && out.bytes[i + 1] == 0xFE) {
      com = out.bytes + i;
      break;
    }
  }
  CHECK(com != NULL && be16(com + 2) == 0xFFFF);
  free(out.bytes);
  comment[FT_JPEG_COMMENT_MAX_BYTES] = 'c';
  comment[FT_JPEG_COMMENT_MAX_BYTES + 1] = '\0';
  memset(&out, 0, sizeof out);
  CHECK(ft_begin_jpeg_stream(8, 8, &set, collect, &out, &js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: comment too long") == 0);
  free(out.bytes);
  free(comment);
}

static void test_freeing_a_null_stream_is_safe(void) {
  ft_free_jpeg_stream(NULL);
  CHECK(1);
}

static void test_coefficients_make_the_same_jpeg_as_rows(void) {
  static const int widths[] = {41, 263};
  static const int heights[] = {128, 300, 7};
  for(int wi = 0; wi < 2; wi++) {
    for(int hi = 0; hi < 3; hi++) {
      int w = widths[wi], h = heights[hi];
      size_t row_bytes = (size_t)w * 3;
      unsigned char* rgb = malloc(row_bytes * (size_t)h);
      unsigned char* band = malloc(row_bytes * 128);
      CHECK(rgb != NULL && band != NULL);
      fill(rgb, w, h, 1);
      ft_jpeg_settings settings;
      ft_init_jpeg_settings(&settings);
      sink_buf from_rows, from_coefficients;
      stream(rgb, w, h, &settings, PUSH_ALL_AT_ONCE, &from_rows);

      memset(&from_coefficients, 0, sizeof from_coefficients);
      ft_jpeg_stream* js;
      ft_err e;
      CHECK(ft_begin_jpeg_stream(w, h, &settings, collect, &from_coefficients,
                                 &js, &e) == 0);
      uint32_t blocks_across = ((uint32_t)w + 7) / 8;
      int16_t* coefficients =
        malloc(blocks_across * 16 * 3 * 64 * sizeof *coefficients);
      CHECK(coefficients != NULL);
      for(int y = 0; y < h; y += 128) {
        int rows = h - y < 128 ? h - y : 128;
        uint32_t block_rows = ((uint32_t)rows + 7) / 8;
        memcpy(band, rgb + (size_t)y * row_bytes, row_bytes * (size_t)rows);
        for(uint32_t r = (uint32_t)rows; r < block_rows * 8; r++) {
          memcpy(band + r * row_bytes, band + (size_t)(rows - 1) * row_bytes,
                 row_bytes);
        }
        ft_quantise_jpeg_blocks(
          band, (uint32_t)w, block_rows,
          ft_get_jpeg_block_tables_matching_the_headers(js), coefficients);
        CHECK(ft_push_jpeg_coefficients(js, coefficients, block_rows, &e) == 0);
      }
      CHECK(ft_end_jpeg_stream(js, &e) == 0);
      ft_free_jpeg_stream(js);
      CHECK(from_rows.n == from_coefficients.n);
      CHECK(memcmp(from_rows.bytes, from_coefficients.bytes, from_rows.n) == 0);
      free(from_rows.bytes);
      free(from_coefficients.bytes);
      free(coefficients);
      free(band);
      free(rgb);
    }
  }
}

static void
test_rows_may_follow_coefficients_as_the_first_rows_allocate_the_band(void) {
  enum { W = 41, H = 300 };
  size_t row_bytes = (size_t)W * 3;
  unsigned char* rgb = malloc(row_bytes * H);
  int16_t* coefficients =
    malloc((size_t)(W + 7) / 8 * 16 * 3 * 64 * sizeof *coefficients);
  CHECK(rgb != NULL && coefficients != NULL);
  fill(rgb, W, H, 1);
  ft_jpeg_settings settings;
  ft_init_jpeg_settings(&settings);
  sink_buf from_rows, mixed;
  stream(rgb, W, H, &settings, PUSH_ALL_AT_ONCE, &from_rows);
  memset(&mixed, 0, sizeof mixed);
  ft_jpeg_stream* js;
  ft_err e;
  CHECK(ft_begin_jpeg_stream(W, H, &settings, collect, &mixed, &js, &e) == 0);
  ft_quantise_jpeg_blocks(rgb, W, 16,
                          ft_get_jpeg_block_tables_matching_the_headers(js),
                          coefficients);
  CHECK(ft_push_jpeg_coefficients(js, coefficients, 16, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb + 128 * row_bytes, H - 128, &e) == 0);
  CHECK(ft_end_jpeg_stream(js, &e) == 0);
  ft_free_jpeg_stream(js);
  CHECK(from_rows.n == mixed.n);
  CHECK(memcmp(from_rows.bytes, mixed.bytes, from_rows.n) == 0);
  free(from_rows.bytes);
  free(mixed.bytes);
  free(coefficients);
  free(rgb);
}

static void test_coefficients_are_refused_mid_band_or_past_the_image(void) {
  unsigned char row[16 * 3] = {0};
  int16_t coefficients[2 * 16 * 3 * 64] = {0};
  ft_jpeg_settings settings;
  ft_init_jpeg_settings(&settings);
  sink_buf out = {0};
  ft_jpeg_stream* js;
  ft_err e;
  CHECK(ft_begin_jpeg_stream(16, 16, &settings, collect, &out, &js, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, row, 1, &e) == 0);
  CHECK(ft_push_jpeg_coefficients(js, coefficients, 1, &e) != 0);
  ft_free_jpeg_stream(js);
  free(out.bytes);
  memset(&out, 0, sizeof out);
  CHECK(ft_begin_jpeg_stream(16, 16, &settings, collect, &out, &js, &e) == 0);
  CHECK(ft_push_jpeg_coefficients(js, coefficients, 3, &e) != 0);
  CHECK(ft_push_jpeg_coefficients(js, coefficients, 2, &e) == 0);
  CHECK(ft_end_jpeg_stream(js, &e) == 0);
  ft_free_jpeg_stream(js);
  free(out.bytes);
}

int main(void) {
  unsigned char* rgb = malloc(257 * 131 * 3);
  CHECK(rgb != NULL);
  test_same_bytes_however_the_rows_are_pushed(rgb);
  test_every_orientation_reads_back_and_0_writes_no_exif(rgb);
  test_sink_gets_a_big_image_in_pieces_of_at_most_4_kib(rgb);
  test_bad_orientation_size_quality_and_row_counts_are_refused(rgb);
  test_failing_sink_fails_the_stream_for_good(rgb);
  test_comment_of_max_bytes_fits_one_marker_one_more_refused();
  test_freeing_a_null_stream_is_safe();
  test_coefficients_make_the_same_jpeg_as_rows();
  test_rows_may_follow_coefficients_as_the_first_rows_allocate_the_band();
  test_coefficients_are_refused_mid_band_or_past_the_image();
  free(rgb);
  return TEST_DONE();
}
