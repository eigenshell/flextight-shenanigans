/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>

#include "ft_icc.h"
#include "ft_jpeg.h"
#include "test/ftest.h"

#define EXIF_ORIENTATION_VALUE_AT 25
#define BIG_ICC_PROFILE_BYTES 150000
#define MARKER_DQT 0xDB

static int ref_orientation_or_0;

typedef enum {
  FILL_RAMPS,
  FILL_NOISE,
  FILL_EXTREMES,
  FILL_FLAT,
  FILL_GRAINY_RAMPS,
  FILL_CLIPPED_SQUARES_ON_A_RAMP
} fill_kind;

static unsigned char* encode_with_libjpeg_turbo(const unsigned char* rgb, int w,
                                                int h, int quality, double ppi,
                                                const unsigned char* icc,
                                                size_t icc_n,
                                                const char* comment,
                                                unsigned long* n) {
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
  if(ref_orientation_or_0) {
    JOCTET exif_orientation_only[32] = {
      'E',  'x',  'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1,
      0x01, 0x12, 0,   3,   0, 0, 0,   1,   0, 0,  0, 0, 0, 0, 0, 0};
    exif_orientation_only[EXIF_ORIENTATION_VALUE_AT] =
      (JOCTET)ref_orientation_or_0;
    jpeg_write_marker(&c, JPEG_APP0 + 1, exif_orientation_only,
                      sizeof exif_orientation_only);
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

static void fill(unsigned char* rgb, int w, int h, fill_kind kind) {
  int x, y, c;
  for(y = 0; y < h; y++)
    for(x = 0; x < w; x++)
      for(c = 0; c < 3; c++) {
        unsigned char* p = rgb + ((size_t)y * w + x) * 3 + c;
        if(kind == FILL_RAMPS)
          *p = (unsigned char)((x * (c + 1) * 7 + y * 3) & 255);
        else if(kind == FILL_NOISE)
          *p = (unsigned char)rnd(256);
        else if(kind == FILL_EXTREMES)
          *p = (((x / 3 + y / 5 + c) & 1) ? 255 : 0);
        else if(kind == FILL_FLAT)
          *p = (unsigned char)(90 + 40 * c);
        else if(kind == FILL_GRAINY_RAMPS)
          *p = (unsigned char)(40 + (x + y) * 160 / (w + h) + rnd(13));
        else if(x > w / 3 && x < w * 2 / 3 && y > h / 3 && y < h * 2 / 3)
          *p = 0;
        else if(x > w / 5 && x < w * 4 / 5 && y > h / 5 && y < h * 4 / 5)
          *p = 255;
        else
          *p = (unsigned char)(x * 255 / w);
      }
}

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

static collected encode_mine_in_random_pushes(const unsigned char* rgb, int w,
                                              int h, int q, double ppi,
                                              const unsigned char* icc,
                                              size_t icc_n, const char* com) {
  collected mine = {NULL, 0};
  ft_jpeg_stream* js;
  ft_err e;
  int y = 0;
  ft_jpeg_settings set;
  ft_init_jpeg_settings(&set);
  set.quality = q;
  set.ppi = ppi;
  set.icc_profile = icc;
  set.icc_profile_length = icc_n;
  set.comment = com;
  set.orientation = (uint32_t)ref_orientation_or_0;
  CHECK(ft_begin_jpeg_stream(w, h, &set, collect, &mine, &js, &e) == 0);
  while(y < h) {
    int chunk_rows_1_to_20 = 1 + rnd(20);
    if(chunk_rows_1_to_20 > h - y) chunk_rows_1_to_20 = h - y;
    CHECK(ft_push_jpeg_rows(js, rgb + (size_t)y * w * 3, chunk_rows_1_to_20,
                            &e) == 0);
    y += chunk_rows_1_to_20;
  }
  CHECK(ft_end_jpeg_stream(js, &e) == 0);
  ft_free_jpeg_stream(js);
  return mine;
}

typedef struct {
  struct jpeg_error_mgr manager;
  jmp_buf on_error;
} decode_errors;

static void jump_out_on_error(j_common_ptr c) {
  longjmp(((decode_errors*)c->err)->on_error, 1);
}

static unsigned char* decode_with_libjpeg_turbo_warning_free(
  const unsigned char* bytes, size_t n, int w, int h) {
  struct jpeg_decompress_struct d;
  decode_errors errors;
  unsigned char* volatile rgb = malloc((size_t)w * h * 3);
  CHECK(rgb != NULL);
  d.err = jpeg_std_error(&errors.manager);
  errors.manager.error_exit = jump_out_on_error;
  if(setjmp(errors.on_error)) {
    jpeg_destroy_decompress(&d);
    free(rgb);
    return NULL;
  }
  jpeg_create_decompress(&d);
  jpeg_mem_src(&d, bytes, (unsigned long)n);
  jpeg_read_header(&d, TRUE);
  d.out_color_space = JCS_RGB;
  d.dct_method = JDCT_ISLOW;
  jpeg_start_decompress(&d);
  CHECK((int)d.output_width == w && (int)d.output_height == h);
  while(d.output_scanline < d.output_height) {
    JSAMPROW row = rgb + (size_t)d.output_scanline * w * 3;
    jpeg_read_scanlines(&d, &row, 1);
  }
  jpeg_finish_decompress(&d);
  CHECK(errors.manager.num_warnings == 0);
  jpeg_destroy_decompress(&d);
  return rgb;
}

static size_t find_first_dqt(const unsigned char* bytes, size_t n) {
  for(size_t i = 0; i + 1 < n; i++) {
    if(bytes[i] == 0xFF && bytes[i + 1] == MARKER_DQT) return i;
  }
  return n;
}

static double get_psnr(const unsigned char* a, const unsigned char* b,
                       size_t count, const unsigned char* only_where_source_is,
                       int value) {
  double squared = 0;
  size_t used = 0;
  for(size_t i = 0; i < count; i++) {
    if(only_where_source_is && only_where_source_is[i] != value) continue;
    double d = (double)a[i] - b[i];
    squared += d * d;
    used++;
  }
  if(used == 0 || squared == 0) return 99;
  return 10 * log10(255.0 * 255.0 * used / squared);
}

typedef struct {
  size_t bytes;
  unsigned char* decoded;
} encoded_and_decoded;

static encoded_and_decoded check_headers_as_libjpeg_and_decode(
  const unsigned char* rgb, int w, int h, int q, double ppi,
  const unsigned char* icc, size_t icc_n, const char* com,
  encoded_and_decoded* reference_or_null) {
  unsigned long rn;
  unsigned char* ref =
    encode_with_libjpeg_turbo(rgb, w, h, q, ppi, icc, icc_n, com, &rn);
  collected mine =
    encode_mine_in_random_pushes(rgb, w, h, q, ppi, icc, icc_n, com);
  size_t header = find_first_dqt(ref, rn);
  CHECK(header < rn);
  CHECK(find_first_dqt(mine.bytes, mine.n) == header);
  CHECK(memcmp(mine.bytes, ref, header) == 0);
  encoded_and_decoded result = {
    mine.n, decode_with_libjpeg_turbo_warning_free(mine.bytes, mine.n, w, h)};
  CHECK(result.decoded != NULL);
  if(reference_or_null) {
    reference_or_null->bytes = rn;
    reference_or_null->decoded =
      decode_with_libjpeg_turbo_warning_free(ref, rn, w, h);
  }
  free(ref);
  free(mine.bytes);
  return result;
}

static void test_every_size_kind_and_quality_decodes_with_libjpeg_headers(
  unsigned char* rgb) {
  static const int SZ[][2] = {{1, 1},   {8, 8},   {7, 9},
                              {17, 33}, {64, 48}, {131, 67}};
  static const int Q[] = {1, 10, 50, 75, 90, 95, 100};
  for(size_t s = 0; s < sizeof SZ / sizeof SZ[0]; s++)
    for(int kind = FILL_RAMPS; kind <= FILL_CLIPPED_SQUARES_ON_A_RAMP; kind++) {
      fill(rgb, SZ[s][0], SZ[s][1], (fill_kind)kind);
      for(size_t q = 0; q < sizeof Q / sizeof Q[0]; q++) {
        ref_orientation_or_0 = (int)((s + q + kind) % 9);
        encoded_and_decoded mine = check_headers_as_libjpeg_and_decode(
          rgb, SZ[s][0], SZ[s][1], Q[q], 0, NULL, 0, NULL, NULL);
        free(mine.decoded);
      }
    }
  ref_orientation_or_0 = 0;
}

static void test_libjpeg_needs_more_bytes_than_mine_for_grain_as_sharp(
  unsigned char* rgb) {
  static const int Q[] = {75, 90, FT_JPEG_EXPORT_QUALITY};
  const int w = 320, h = 200;
  size_t count = (size_t)w * h * 3;
  fill(rgb, w, h, FILL_GRAINY_RAMPS);
  for(size_t q = 0; q < sizeof Q / sizeof Q[0]; q++) {
    encoded_and_decoded mine = check_headers_as_libjpeg_and_decode(
      rgb, w, h, Q[q], 0, NULL, 0, NULL, NULL);
    double mine_psnr = get_psnr(rgb, mine.decoded, count, NULL, 0);
    unsigned char* ref = NULL;
    unsigned long ref_bytes = 0;
    int ref_q = 0;
    while(ref_bytes < mine.bytes && ref_q < 100) {
      free(ref);
      ref_q++;
      ref = encode_with_libjpeg_turbo(rgb, w, h, ref_q, 0, NULL, 0, NULL,
                                      &ref_bytes);
    }
    unsigned char* ref_decoded =
      decode_with_libjpeg_turbo_warning_free(ref, ref_bytes, w, h);
    double ref_psnr = get_psnr(rgb, ref_decoded, count, NULL, 0);
    if(!(ref_psnr < mine_psnr))
      fprintf(stderr, "q%d: %zu bytes %.2f dB; libjpeg q%d %lu bytes %.2f dB\n",
              Q[q], mine.bytes, mine_psnr, ref_q, ref_bytes, ref_psnr);
    CHECK(ref_psnr < mine_psnr);
    free(mine.decoded);
    free(ref);
    free(ref_decoded);
  }
}

static void test_clipped_black_and_white_ring_less_than_libjpeg(
  unsigned char* rgb) {
  static const int Q[] = {75, 90, FT_JPEG_EXPORT_QUALITY};
  const int w = 257, h = 131;
  size_t count = (size_t)w * h * 3;
  fill(rgb, w, h, FILL_CLIPPED_SQUARES_ON_A_RAMP);
  for(size_t q = 0; q < sizeof Q / sizeof Q[0]; q++) {
    encoded_and_decoded ref;
    encoded_and_decoded mine = check_headers_as_libjpeg_and_decode(
      rgb, w, h, Q[q], 0, NULL, 0, NULL, &ref);
    for(int extreme = 0; extreme <= 255; extreme += 255) {
      double mine_psnr = get_psnr(rgb, mine.decoded, count, rgb, extreme);
      double ref_psnr = get_psnr(rgb, ref.decoded, count, rgb, extreme);
      if(!(mine_psnr > ref_psnr))
        fprintf(stderr, "q%d at %d: %.2f vs %.2f dB\n", Q[q], extreme,
                mine_psnr, ref_psnr);
      CHECK(mine_psnr > ref_psnr);
    }
    free(mine.decoded);
    free(ref.decoded);
  }
}

static void test_share_settings_quality_density_icc_comment_and_turn(
  unsigned char* rgb, const unsigned char* icc, size_t icc_n) {
  static const struct {
    int orientation;
    double ppi;
    int has_icc;
    const char* comment;
  } CASES[] = {{5, 1411.2, 1, "emulsion=portra400\ncmyd=0 2 0 -1\n"},
               {0, 70000, 1, ""},
               {0, 0.3, 0, "x"}};
  fill(rgb, 320, 200, FILL_RAMPS);
  for(size_t c = 0; c < sizeof CASES / sizeof CASES[0]; c++) {
    ref_orientation_or_0 = CASES[c].orientation;
    encoded_and_decoded mine = check_headers_as_libjpeg_and_decode(
      rgb, 320, 200, FT_JPEG_EXPORT_QUALITY, CASES[c].ppi,
      CASES[c].has_icc ? icc : NULL, CASES[c].has_icc ? icc_n : 0,
      CASES[c].comment, NULL);
    free(mine.decoded);
  }
  ref_orientation_or_0 = 0;
}

static void test_icc_profile_over_one_app2_is_chunked_as_libjpeg_does(
  unsigned char* rgb) {
  unsigned char* big = malloc(BIG_ICC_PROFILE_BYTES);
  CHECK(big != NULL);
  for(size_t s = 0; s < BIG_ICC_PROFILE_BYTES; s++) {
    big[s] = (unsigned char)rnd(256);
  }
  for(int orientation = 0; orientation <= 5; orientation += 5) {
    ref_orientation_or_0 = orientation;
    encoded_and_decoded mine = check_headers_as_libjpeg_and_decode(
      rgb, 64, 48, 80, 300, big, BIG_ICC_PROFILE_BYTES,
      orientation ? "x" : NULL, NULL);
    free(mine.decoded);
  }
  ref_orientation_or_0 = 0;
  free(big);
}

int main(void) {
  unsigned char icc[FT_ICC_MAX_BYTES];
  size_t icc_n = ft_build_icc_profile(FT_SPACE_SRGB, icc, sizeof icc);
  CHECK(icc_n > 0);
  unsigned char* rgb = malloc(320 * 200 * 3);
  CHECK(rgb != NULL);
  test_every_size_kind_and_quality_decodes_with_libjpeg_headers(rgb);
  test_libjpeg_needs_more_bytes_than_mine_for_grain_as_sharp(rgb);
  test_clipped_black_and_white_ring_less_than_libjpeg(rgb);
  test_share_settings_quality_density_icc_comment_and_turn(rgb, icc, icc_n);
  test_icc_profile_over_one_app2_is_chunked_as_libjpeg_does(rgb);
  free(rgb);
  return TEST_DONE();
}
