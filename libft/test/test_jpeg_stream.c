/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_jpeg's stream: the same bytes as the whole-image encoder with the
 * same settings (standard tables), whatever the sizes (not multiples of
 * 8) and however the rows are pushed; the EXIF Orientation read back. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_icc.h"
#include "ft_jpeg.h"
#include "test/ftest.h"

/* the sink: the pieces end to end */
typedef struct {
  unsigned char* bytes;
  size_t n, cap;
  size_t pieces, largest;
  /* fail the piece with this number (0: never) */
  size_t fail_at;
} sink_buf;

static int32_t collect(void* context, const uint8_t* bytes, size_t length) {
  sink_buf* s = context;
  s->pieces++;
  if(length > s->largest) s->largest = length;
  if(s->fail_at && s->pieces == s->fail_at) return -1;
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

/* pushes: 1 = a row a call, 2 = random chunks 1..20, 0 = all at once */
static void stream(const unsigned char* rgb, int w, int h,
                   const ft_jpeg_settings* s, int pushes, sink_buf* out) {
  ft_jpeg_stream* js;
  ft_err e;
  int y = 0;
  memset(out, 0, sizeof *out);
  CHECK(ft_begin_jpeg_stream(w, h, s, collect, out, &js, &e) == 0);
  while(y < h) {
    int k = pushes == 1 ? 1 : pushes == 2 ? 1 + rnd(20) : h;
    if(k > h - y) k = h - y;
    CHECK(ft_push_jpeg_rows(js, rgb + (size_t)y * w * 3, k, &e) == 0);
    y += k;
  }
  CHECK(ft_end_jpeg_stream(js, &e) == 0);
  ft_free_jpeg_stream(js);
}

static uint32_t be16(const unsigned char* p) { return (p[0] << 8) | p[1]; }

/* the Orientation of the JPEG's EXIF APP1 (0: none): walk the markers to
 * SOS, read IFD0 (either byte order) */
static uint32_t read_orientation(const unsigned char* b, size_t n) {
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

int main(void) {
  static const int SZ[][2] = {{1, 1},   {8, 8},   {7, 9},   {17, 33},
                              {64, 48}, {33, 16}, {16, 17}, {257, 131}};
  static const int Q[] = {1, 50, 90, 100};
  unsigned char icc[FT_ICC_MAX_BYTES], *rgb = malloc(257 * 131 * 3);
  size_t icc_n = ft_build_icc_profile(FT_SPACE_SRGB, icc, sizeof icc);
  size_t s, q;
  int kind, pushes;
  uint32_t o;
  ft_jpeg_settings set;
  ft_jpeg_stream* js;
  sink_buf out;
  ft_err e;

  CHECK(rgb != NULL && icc_n > 0);
  for(s = 0; s < sizeof SZ / sizeof SZ[0]; s++)
    for(kind = 0; kind < 2; kind++)
      for(q = 0; q < sizeof Q / sizeof Q[0]; q++)
        for(pushes = 0; pushes < 3; pushes++) {
          int w = SZ[s][0], h = SZ[s][1];
          unsigned char* whole;
          size_t wn;
          fill(rgb, w, h, kind);
          ft_init_jpeg_settings(&set);
          set.quality = Q[q];
          set.is_standard_huffman = true;
          set.orientation = (uint32_t)(1 + (s + q) % 8);
          set.ppi = 1411.2;
          set.icc_profile = icc;
          set.icc_profile_length = icc_n;
          set.comment = "emulsion=portra400\n";
          CHECK(ft_encode_jpeg_with(rgb, w, h, &set, &whole, &wn, &e) == 0);
          stream(rgb, w, h, &set, pushes, &out);
          if(out.n != wn || memcmp(out.bytes, whole, wn) != 0) {
            fprintf(stderr, "%dx%d q%d kind %d pushes %d: differ\n", w, h, Q[q],
                    kind, pushes);
            CHECK(0);
          }
          CHECK(read_orientation(out.bytes, out.n) == set.orientation);
          free(whole);
          free(out.bytes);
        }

  /* every orientation read back; 0 writes no EXIF */
  fill(rgb, 40, 24, 0);
  for(o = 0; o <= 8; o++) {
    ft_init_jpeg_settings(&set);
    set.is_standard_huffman = true;
    set.orientation = o;
    stream(rgb, 40, 24, &set, 2, &out);
    CHECK(read_orientation(out.bytes, out.n) == o);
    free(out.bytes);
  }
  /* the optimal tables and EXIF too (the whole-image encoder only) */
  {
    unsigned char* whole;
    size_t wn;
    ft_init_jpeg_settings(&set);
    set.orientation = 5;
    CHECK(ft_encode_jpeg_with(rgb, 40, 24, &set, &whole, &wn, &e) == 0);
    CHECK(read_orientation(whole, wn) == 5);
    free(whole);
  }
  /* a big image: the sink gets it in pieces of at most the 4 KiB buffer */
  fill(rgb, 257, 131, 1);
  ft_init_jpeg_settings(&set);
  set.is_standard_huffman = true;
  stream(rgb, 257, 131, &set, 1, &out);
  CHECK(out.n > 16 * 4096 && out.pieces >= out.n / 4096 && out.largest <= 4096);
  free(out.bytes);

  /* refusals */
  ft_init_jpeg_settings(&set);
  CHECK(ft_begin_jpeg_stream(8, 8, &set, collect, &out, &js, &e) == -1);
  CHECK(strcmp(e.message,
               "jpeg: a stream needs the standard Huffman "
               "tables") == 0 &&
        js == NULL);
  set.is_standard_huffman = true;
  set.orientation = 9;
  CHECK(ft_begin_jpeg_stream(8, 8, &set, collect, &out, &js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: orientation 9 (0, 1..8)") == 0);
  set.orientation = 1;
  CHECK(ft_begin_jpeg_stream(0, 8, &set, collect, &out, &js, &e) == -1);
  memset(&out, 0, sizeof out);
  CHECK(ft_begin_jpeg_stream(8, 10, &set, collect, &out, &js, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb, 9, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb, 2, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: 11 rows past the image's 10") == 0);
  CHECK(ft_end_jpeg_stream(js, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: 9 of 10 rows") == 0);
  ft_free_jpeg_stream(js);
  free(out.bytes);
  /* a failing sink fails the stream, and it stays over */
  memset(&out, 0, sizeof out);
  out.fail_at = 2;
  CHECK(ft_begin_jpeg_stream(64, 64, &set, collect, &out, &js, &e) == 0);
  CHECK(ft_push_jpeg_rows(js, rgb, 64, &e) == -1);
  CHECK(strcmp(e.message, "jpeg: the sink failed") == 0);
  CHECK(ft_end_jpeg_stream(js, &e) == -1);
  ft_free_jpeg_stream(js);
  free(out.bytes);
  free(rgb);
  return TEST_DONE();
}
