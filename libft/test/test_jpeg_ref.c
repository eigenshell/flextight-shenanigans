/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft_jpeg's stream against libjpeg-turbo: with the same settings
 * (defaults, jpeg_set_quality(q, TRUE), the standard Huffman tables, 4:4:4,
 * the integer DCT) both write the same bytes, with and without EXIF.
 * libjpeg is the oracle here only; libft never links it. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* jpeglib.h uses FILE and size_t without including <stdio.h> itself,
 * so it has to come after the standard headers. Keep clang-format from
 * sorting it to the top. */
/* clang-format off */
#include <jpeglib.h>
/* clang-format on */

#include "ft_icc.h"
#include "ft_jpeg.h"
#include "test/ftest.h"

/* the EXIF Orientation (0: none) for the next comparisons */
static int ref_orientation;

/* libjpeg-turbo with the stream's settings */
static unsigned char* ref_encode(const unsigned char* rgb, int w, int h,
                                 int quality, double ppi,
                                 const unsigned char* icc, size_t icc_n,
                                 const char* comment, unsigned long* n) {
  struct jpeg_compress_struct c;
  struct jpeg_error_mgr em;
  unsigned char* out = NULL;
  c.err = jpeg_std_error(&em);
  jpeg_create_compress(&c);
  *n = 0;
  jpeg_mem_dest(&c, &out, n);
  c.image_width = (JDIMENSION)w;
  c.image_height = (JDIMENSION)h;
  c.input_components = 3;
  c.in_color_space = JCS_RGB;
  jpeg_set_defaults(&c);
  jpeg_set_quality(&c, quality, TRUE);
  c.optimize_coding = FALSE;
  c.comp_info[0].h_samp_factor = c.comp_info[0].v_samp_factor = 1;
  c.comp_info[1].h_samp_factor = c.comp_info[1].v_samp_factor = 1;
  c.comp_info[2].h_samp_factor = c.comp_info[2].v_samp_factor = 1;
  if(ppi > 0) {
    long d = (long)(ppi + 0.5);
    c.density_unit = 1;
    c.X_density = c.Y_density = (UINT16)(d < 1 ? 1 : d > 65535 ? 65535 : d);
  }
  jpeg_start_compress(&c, TRUE);
  if(ref_orientation) {
    /* Exif, MM TIFF header, IFD0: Orientation SHORT 1, no next IFD */
    JOCTET exif[32] = {'E', 'x', 'i', 'f', 0, 0,    'M',  'M', 0, 42, 0,
                       0,   0,   8,   0,   1, 0x01, 0x12, 0,   3, 0,  0,
                       0,   1,   0,   0,   0, 0,    0,    0,   0, 0};
    exif[25] = (JOCTET)ref_orientation;
    jpeg_write_marker(&c, JPEG_APP0 + 1, exif, sizeof exif);
  }
  if(icc && icc_n) jpeg_write_icc_profile(&c, icc, (unsigned int)icc_n);
  if(comment && *comment)
    jpeg_write_marker(&c, JPEG_COM, (const JOCTET*)comment,
                      (unsigned int)strlen(comment));
  while(c.next_scanline < c.image_height) {
    JSAMPROW row = (JSAMPROW)(rgb + (size_t)c.next_scanline * w * 3);
    jpeg_write_scanlines(&c, &row, 1);
  }
  jpeg_finish_compress(&c);
  jpeg_destroy_compress(&c);
  return out;
}

static unsigned long lcg = 12345;
static int rnd(int n) {
  lcg = lcg * 1103515245UL + 12345UL;
  return (int)((lcg >> 16) % (unsigned long)n);
}

/* kinds: 0 ramps, 1 noise, 2 extremes (0/255 blocks), 3 flat */
static void fill(unsigned char* rgb, int w, int h, int kind) {
  int x, y, c;
  for(y = 0; y < h; y++)
    for(x = 0; x < w; x++)
      for(c = 0; c < 3; c++) {
        unsigned char* p = rgb + ((size_t)y * w + x) * 3 + c;
        if(kind == 0)
          *p = (unsigned char)((x * (c + 1) * 7 + y * 3) & 255);
        else if(kind == 1)
          *p = (unsigned char)rnd(256);
        else if(kind == 2)
          *p = (((x / 3 + y / 5 + c) & 1) ? 255 : 0);
        else
          *p = (unsigned char)(90 + 40 * c);
      }
}

/* the stream's pieces, end to end */
typedef struct {
  unsigned char* bytes;
  size_t n;
} collected;

static int32_t collect(void* context, const uint8_t* bytes, size_t length) {
  collected* c = context;
  c->bytes = realloc(c->bytes, c->n + length);
  CHECK(c->bytes != NULL);
  memcpy(c->bytes + c->n, bytes, length);
  c->n += length;
  return 0;
}

static int same(const unsigned char* rgb, int w, int h, int q, double ppi,
                const unsigned char* icc, size_t icc_n, const char* com) {
  unsigned long rn;
  unsigned char* ref = ref_encode(rgb, w, h, q, ppi, icc, icc_n, com, &rn);
  collected mine = {NULL, 0};
  ft_jpeg_stream* js;
  ft_err e;
  int ok, y = 0;
  ft_jpeg_settings set;
  ft_init_jpeg_settings(&set);
  set.quality = q;
  set.ppi = ppi;
  set.icc_profile = icc;
  set.icc_profile_length = icc_n;
  set.comment = com;
  set.orientation = (uint32_t)ref_orientation;
  if(ft_begin_jpeg_stream(w, h, &set, collect, &mine, &js, &e)) {
    fprintf(stderr, "ft_begin_jpeg_stream: %s\n", e.message);
    free(ref);
    return 0;
  }
  /* rows in chunks of 1..20 */
  while(y < h) {
    int k = 1 + rnd(20);
    if(k > h - y) k = h - y;
    CHECK(ft_push_jpeg_rows(js, rgb + (size_t)y * w * 3, k, &e) == 0);
    y += k;
  }
  CHECK(ft_end_jpeg_stream(js, &e) == 0);
  ft_free_jpeg_stream(js);
  ok = mine.n == rn && memcmp(mine.bytes, ref, rn) == 0;
  if(!ok) {
    size_t i = 0;
    while(i < mine.n && i < rn && mine.bytes[i] == ref[i]) i++;
    fprintf(stderr, "%dx%d q%d: %zu vs %lu bytes, first diff at %zu\n", w, h, q,
            mine.n, rn, i);
  }
  free(ref);
  free(mine.bytes);
  return ok;
}

int main(void) {
  static const int SZ[][2] = {{1, 1},   {8, 8},   {7, 9},
                              {17, 33}, {64, 48}, {257, 131}};
  static const int Q[] = {1, 10, 50, 75, 90, 95, 100};
  unsigned char icc[FT_ICC_MAX_BYTES], *big, *rgb;
  size_t icc_n = ft_build_icc_profile(FT_SPACE_SRGB, icc, sizeof icc);
  size_t s, q;
  int kind;

  CHECK(icc_n > 0);
  rgb = malloc(320 * 200 * 3);
  CHECK(rgb != NULL);
  /* every size, kind and quality, with and without EXIF */
  for(s = 0; s < sizeof SZ / sizeof SZ[0]; s++)
    for(kind = 0; kind < 4; kind++) {
      fill(rgb, SZ[s][0], SZ[s][1], kind);
      for(q = 0; q < sizeof Q / sizeof Q[0]; q++) {
        ref_orientation = (int)((s + q + kind) % 9);
        CHECK(same(rgb, SZ[s][0], SZ[s][1], Q[q], 0, NULL, 0, NULL));
      }
    }
  /* the share's settings: q90, density, ICC, comment, the turn */
  ref_orientation = 5;
  fill(rgb, 320, 200, 0);
  CHECK(same(rgb, 320, 200, FT_JPEG_QUALITY, 1411.2, icc, icc_n,
             "emulsion=portra400\ncmyd=0 2 0 -1\n"));
  ref_orientation = 0;
  CHECK(same(rgb, 320, 200, FT_JPEG_QUALITY, 70000, icc, icc_n, ""));
  CHECK(same(rgb, 320, 200, FT_JPEG_QUALITY, 0.3, NULL, 0, "x"));
  /* an ICC profile over one APP2 marker: chunked as libjpeg does */
  big = malloc(150000);
  CHECK(big != NULL);
  for(s = 0; s < 150000; s++) big[s] = (unsigned char)rnd(256);
  CHECK(same(rgb, 64, 48, 80, 300, big, 150000, NULL));
  ref_orientation = 5;
  CHECK(same(rgb, 64, 48, 80, 300, big, 150000, "x"));
  ref_orientation = 0;
  free(big);
  free(rgb);
  return TEST_DONE();
}
