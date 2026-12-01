/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_dust_model: the page's dust.bin read and laid out as the old
 * dust.js did (its packed weights byte for byte), its refusals, the
 * blurs' kernels and the ellipse masks. Run from quixote/engine (make
 * test): the network is ../www/dust.bin. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_sha256.h"
#include "qx_dust_model.h"
#include "test/ftest.h"

#define DUST_BIN "../www/dust.bin"

/* the file's bytes (malloc'd), their count in *length */
static uint8_t* read_file(const char* path, size_t* length) {
  FILE* file = fopen(path, "rb");
  CHECK(file != NULL);
  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);
  uint8_t* bytes = malloc((size_t)size);
  CHECK(bytes != NULL && fread(bytes, 1, (size_t)size, file) == (size_t)size);
  fclose(file);
  *length = (size_t)size;
  return bytes;
}

static void test_the_network(void) {
  size_t length = 0;
  uint8_t* bytes = read_file(DUST_BIN, &length);
  qx_dust_model model;
  ft_err error;
  CHECK(qx_dust_model_read(bytes, length, &model, &error) == 0);
  static const uint32_t WIDTHS[] = {16, 32, 48, 48, 48};
  CHECK(memcmp(model.widths, WIDTHS, sizeof WIDTHS) == 0);
  CHECK(model.shapes[0].out == 16 && model.shapes[0].in == QX_DUST_PLANES);
  CHECK(model.shapes[QX_DUST_CONVS - 1].out == 3);
  CHECK(model.shapes[QX_DUST_CONVS - 1].kernel == 1);
  CHECK(model.weights_at[QX_DUST_CONVS - 1] == 301200);
  CHECK(model.biases_at[QX_DUST_CONVS - 1] == 301248);
  /* pinned: the old dust.js's dustPack of this file, its floats' SHA-256
   * (the shaders read these bytes) */
  CHECK(model.data_count == 301252);
  uint8_t digest[FT_SHA256_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  ft_sha256((const uint8_t*)model.data, model.data_count * sizeof(float),
            digest);
  ft_sha256_hex(digest, hex);
  CHECK(strcmp(hex,
               "417df30e54adc120eade8cd8a7c0b949cf80e1987db84e3f97e8dc"
               "9bc8df9a21") == 0);
  char* layout = qx_dust_model_layout(&model);
  CHECK(layout != NULL);
  CHECK(strstr(layout, "\"widths\":[16,32,48,48,48],\"shapes\":[[16,7,3],") ==
        layout + 1);
  CHECK(strstr(layout,
               "\"k0\":{\"input\":{\"at\":0,\"r\":16},\"gate\":{\"at\":33,"
               "\"r\":6},\"weight\":{\"at\":46,\"r\":4},\"colour\":{\"at\":"
               "55,\"r\":16}},\"ellipse\":[0,186,5242852]}") != NULL);
  free(layout);
  qx_dust_model_free(&model);
  qx_dust_model_free(&model);

  /* one byte changed: another file, refused by its digest */
  bytes[length / 2] ^= 1;
  CHECK(qx_dust_model_read(bytes, length, &model, &error) == -1);
  static const char REFUSED[] =
    "dust.bin is not the dust network this page was measured with (SHA-256 ";
  CHECK(strncmp(error.message, REFUSED, sizeof REFUSED - 1) == 0);
  CHECK(strstr(error.message, "..., wants da6f2597ce03...)") != NULL);
  CHECK(model.data == NULL);
  free(bytes);
}

/* a network file of these widths (its convs zero), conv odd_conv taking
 * odd_in inputs (odd_in 0: none changed) -> its bytes (malloc'd) */
static uint8_t* make_network(const uint32_t* widths, uint32_t count,
                             uint32_t odd_conv, uint32_t odd_in,
                             size_t* length) {
  qx_dust_shape shapes[QX_DUST_CONVS];
  /* as make_shapes in the module: down, up, the last 1x1 */
  size_t n = 0;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    shapes[n++] = (qx_dust_shape){widths[k], k ? widths[k - 1] : 7, 3};
    shapes[n++] = (qx_dust_shape){widths[k], widths[k], 3};
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    shapes[n++] = (qx_dust_shape){widths[k], widths[k + 1] + widths[k], 3};
    shapes[n++] = (qx_dust_shape){widths[k], widths[k], 3};
  }
  shapes[n] = (qx_dust_shape){3, widths[0], 1};
  if(odd_in > 0) shapes[odd_conv].in = odd_in;
  size_t size = 12;
  for(uint32_t c = 0; c < count; c++) {
    const qx_dust_shape* s = &shapes[c % QX_DUST_CONVS];
    size +=
      12 + 8 * (size_t)s->out + (size_t)s->out * s->in * s->kernel * s->kernel;
  }
  uint8_t* bytes = calloc(size, 1);
  memcpy(bytes, "FTDM", 4);
  ft_write_little_endian32(bytes + 4, 2);
  ft_write_little_endian32(bytes + 8, count);
  size_t at = 12;
  for(uint32_t c = 0; c < count; c++) {
    const qx_dust_shape* s = &shapes[c % QX_DUST_CONVS];
    ft_write_little_endian32(bytes + at, s->out);
    ft_write_little_endian32(bytes + at + 4, s->in);
    ft_write_little_endian32(bytes + at + 8, s->kernel);
    at +=
      12 + 8 * (size_t)s->out + (size_t)s->out * s->in * s->kernel * s->kernel;
  }
  *length = size;
  return bytes;
}

/* parsed (no pin): refused with a message starting with want; "" fits */
static int parse_says(const uint8_t* bytes, size_t length, const char* want) {
  qx_dust_model model;
  ft_err error;
  int rc = qx_dust_model_parse(bytes, length, &model, &error);
  qx_dust_model_free(&model);
  if(want[0] == '\0') return rc == 0;
  int same = rc == -1 && strncmp(error.message, want, strlen(want)) == 0;
  if(same == 0)
    fprintf(stderr, "said \"%s\", want \"%s\"\n", error.message, want);
  return same;
}

static void test_refusals(void) {
  static const uint32_t FITS[] = {16, 16, 32, 32, 32};
  size_t length = 0;
  uint8_t* bytes = make_network(FITS, QX_DUST_CONVS, 0, 0, &length);
  CHECK(parse_says(bytes, length, ""));
  CHECK(parse_says(bytes, 11, "dust.bin: not a dust network"));
  CHECK(parse_says(bytes, length - 1, "dust.bin: ends early"));
  bytes[4] = 3;
  CHECK(parse_says(bytes, length, "dust.bin: version 3, this page reads 2"));
  bytes[4] = 2;
  bytes[0] = 'X';
  CHECK(parse_says(bytes, length, "dust.bin: not a dust network"));
  free(bytes);
  /* a conv more: one past the shape, or its bytes not there */
  bytes = make_network(FITS, QX_DUST_CONVS + 1, 0, 0, &length);
  CHECK(parse_says(bytes, length,
                   "dust.bin: 20 convs, a U-Net of 5 levels "
                   "has 19"));
  ft_write_little_endian32(bytes + 8, QX_DUST_CONVS);
  CHECK(parse_says(bytes, length, "dust.bin: 1148 bytes past its last conv"));
  free(bytes);
  /* a width not a multiple of 16 */
  static const uint32_t EIGHT[] = {8, 16, 32, 32, 32};
  bytes = make_network(EIGHT, QX_DUST_CONVS, 0, 0, &length);
  CHECK(parse_says(bytes, length,
                   "dust.bin: channels 8 16 32 32 32: each a multiple of 16"));
  free(bytes);
  /* conv 1 of another input count (its bytes all there) */
  bytes = make_network(FITS, QX_DUST_CONVS, 1, 9, &length);
  CHECK(parse_says(bytes, length, "dust.bin: conv 1 is 16x9x3, not 16x16x3"));
  free(bytes);
}

static void test_kernels(void) {
  double taps[64];
  CHECK(qx_dust_gauss(4, taps, 64) == 33);
  CHECK(qx_dust_gauss(1.5, taps, 64) == 13);
  CHECK(qx_dust_gauss(1, taps, 64) == 9);
  CHECK(qx_dust_gauss(4, taps, 32) == 0);
  qx_dust_gauss(1.5, taps, 64);
  double sum = 0;
  for(int i = 0; i < 13; i++) sum += taps[i];
  CHECK_NEAR(sum, 1, 1e-12);
  CHECK(taps[6] > taps[5] && taps[5] == taps[7]);
  /* the old dust.js's dustEllipse: a plus for r 1, a disc for r 2 */
  CHECK(qx_dust_ellipse(0) == 0);
  CHECK(qx_dust_ellipse(1) == 186);
  CHECK(qx_dust_ellipse(2) == 5242852);
}

int main(void) {
  test_the_network();
  test_refusals();
  test_kernels();
  return TEST_DONE();
}
