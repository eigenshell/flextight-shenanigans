/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_dust_model: dust.bin checked and laid out for the page's shaders
 * (qx_dust_model.h). */
#include "qx_dust_model.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_endian.h"
#include "ft_sha256.h"
#include "ft_text.h"

/* the file's header: "FTDM", version, conv count */
#define HEADER_BYTES 12
/* the version this engine reads */
#define MODEL_VERSION 2
/* a conv's own header: out, in, kernel */
#define CONV_HEADER_BYTES 12
/* the hex digits of a digest the refusal shows */
#define DIGEST_SHOWN 12
/* the conv shader's outputs per thread: every width a multiple of it */
#define WIDTH_MULTIPLE 16

/* where one conv sits in the file */
typedef struct conv_place {
  /* its shape as the file says */
  qx_dust_shape shape;
  /* the byte offsets of its scales, its int8 weights and its biases */
  size_t scales_at;
  size_t weights_at;
  size_t biases_at;
} conv_place;

/* the blurs' sigmas (pixels): the input's blurred copy, the gate's soft
 * edge, the colour weight's edge, the colour smoothing */
static const struct {
  const char* name;
  double sigma;
} BLURS[] = {
  {"input", 4},
  {"gate", 1.5},
  {"weight", 1},
  {"colour", 4},
};
/* (C99 has no static assert: a negative array size fails the build) */
typedef char
  blurs_are_qx_dust_blurs[sizeof BLURS / sizeof BLURS[0] == QX_DUST_BLURS ? 1
                                                                          : -1];

/* the convs of a network of these channels per level: [out, in, kernel];
 * down 0..4, up 3..0, the last 1x1 */
static void make_shapes(const uint32_t* widths, qx_dust_shape* shapes) {
  size_t n = 0;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    uint32_t in = k > 0 ? widths[k - 1] : QX_DUST_PLANES;
    shapes[n++] = (qx_dust_shape){widths[k], in, 3};
    shapes[n++] = (qx_dust_shape){widths[k], widths[k], 3};
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    shapes[n++] = (qx_dust_shape){widths[k], widths[k + 1] + widths[k], 3};
    shapes[n++] = (qx_dust_shape){widths[k], widths[k], 3};
  }
  shapes[n] = (qx_dust_shape){3, widths[0], 1};
}

/* the file's digest is the pinned one; else -1 with the refusal */
static int check_digest(const uint8_t* bytes, size_t length, ft_err* error) {
  uint8_t digest[FT_SHA256_BYTES];
  char hex[FT_SHA256_HEX_BYTES];
  ft_sha256(bytes, length, digest);
  ft_sha256_hex(digest, hex);
  if(strcmp(hex, QX_DUST_SHA256) == 0) return 0;
  return ft_fail(error,
                 "dust.bin is not the dust network this page was measured "
                 "with (SHA-256 %.*s..., wants %.*s...)",
                 DIGEST_SHOWN, hex, DIGEST_SHOWN, QX_DUST_SHA256);
}

/* Each conv's place in the file, checked to fit in it, into *places
 * (malloc'd, count of them). -1 with the refusal. */
static int find_convs(const uint8_t* bytes, size_t length, uint32_t count,
                      conv_place** places, ft_err* error) {
  *places = malloc((count > 0 ? count : 1) * sizeof **places);
  if(*places == NULL) return ft_fail(error, "out of memory");
  size_t at = HEADER_BYTES;
  for(uint32_t n = 0; n < count; n++) {
    if(at + CONV_HEADER_BYTES > length)
      return ft_fail(error, "dust.bin: ends early");
    conv_place* place = &(*places)[n];
    place->shape.out = ft_read_little_endian32(bytes + at);
    place->shape.in = ft_read_little_endian32(bytes + at + 4);
    place->shape.kernel = ft_read_little_endian32(bytes + at + 8);
    at += CONV_HEADER_BYTES;
    /* in doubles: a broken file's numbers may overflow size_t's sums */
    double out = place->shape.out;
    double weights =
      out * place->shape.in * place->shape.kernel * place->shape.kernel;
    /* a float32 scale and a float32 bias per output, an int8 per weight */
    if((double)at + 8 * out + weights > (double)length)
      return ft_fail(error, "dust.bin: ends early");
    place->scales_at = at;
    place->weights_at = at + 4 * (size_t)place->shape.out;
    place->biases_at = place->weights_at + (size_t)weights;
    at = place->biases_at + 4 * (size_t)place->shape.out;
  }
  if(at != length) {
    return ft_fail(error, "dust.bin: %zu bytes past its last conv",
                   length - at);
  }
  return 0;
}

/* the file's convs against the U-Net of its widths */
static int check_shapes(const conv_place* places, uint32_t count,
                        qx_dust_model* model, ft_err* error) {
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    uint32_t n = 2 * (uint32_t)k;
    model->widths[k] = n < count ? places[n].shape.out : 0;
  }
  make_shapes(model->widths, model->shapes);
  if(count != QX_DUST_CONVS) {
    return ft_fail(error, "dust.bin: %u convs, a U-Net of %d levels has %d",
                   (unsigned)count, QX_DUST_LEVELS, QX_DUST_CONVS);
  }
  for(uint32_t n = 0; n < count; n++) {
    const qx_dust_shape* is = &places[n].shape;
    const qx_dust_shape* want = &model->shapes[n];
    if(is->out != want->out ||
       is->in != want->in ||
       is->kernel != want->kernel) {
      return ft_fail(error, "dust.bin: conv %u is %ux%ux%u, not %ux%ux%u",
                     (unsigned)n, (unsigned)is->out, (unsigned)is->in,
                     (unsigned)is->kernel, (unsigned)want->out,
                     (unsigned)want->in, (unsigned)want->kernel);
    }
  }
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    if(model->widths[k] % WIDTH_MULTIPLE == 0) continue;
    return ft_fail(error,
                   "dust.bin: channels %u %u %u %u %u: each a multiple "
                   "of 16",
                   (unsigned)model->widths[0], (unsigned)model->widths[1],
                   (unsigned)model->widths[2], (unsigned)model->widths[3],
                   (unsigned)model->widths[4]);
  }
  return 0;
}

static float read_float(const uint8_t* at) {
  uint32_t bits = ft_read_little_endian32(at);
  float value;
  /* the four bytes are an IEEE float: copied, not converted */
  memcpy(&value, &bits, sizeof value);
  return value;
}

/* count floats rounded up to a multiple of 4 (a vec4 each in WGSL) */
static size_t round_to_four(size_t count) { return (count + 3) / 4 * 4; }

/* the weights unpacked (int8 x its output's scale) into the shaders'
 * layout */
static void pack_weights(const uint8_t* bytes, const conv_place* places,
                         qx_dust_model* model) {
  for(size_t n = 0; n < QX_DUST_CONVS; n++) {
    const conv_place* place = &places[n];
    uint32_t out = place->shape.out;
    uint32_t in = place->shape.in;
    uint32_t taps = place->shape.kernel * place->shape.kernel;
    float* weights = model->data + model->weights_at[n];
    for(uint32_t o = 0; o < out; o++) {
      double scale = read_float(bytes + place->scales_at + 4 * (size_t)o);
      for(uint32_t i = 0; i < in; i++) {
        for(uint32_t q = 0; q < taps; q++) {
          size_t from = ((size_t)o * in + i) * taps + q;
          int8_t stored = (int8_t)bytes[place->weights_at + from];
          /* the page's: a double product, rounded once to a float */
          float weight = (float)(stored * scale);
          /* 3x3: [in][ky*3+kx][out]; the 1x1: as stored, [out][in] */
          size_t to = taps == 9 ? ((size_t)i * 9 + q) * out + o : from;
          weights[to] = weight;
        }
      }
    }
    float* biases = model->data + model->biases_at[n];
    for(uint32_t o = 0; o < out; o++) {
      biases[o] = read_float(bytes + place->biases_at + 4 * (size_t)o);
    }
  }
}

int qx_dust_model_read(const uint8_t* bytes, size_t length,
                       qx_dust_model* model, ft_err* error) {
  memset(model, 0, sizeof *model);
  if(check_digest(bytes, length, error) != 0) return -1;
  return qx_dust_model_parse(bytes, length, model, error);
}

int qx_dust_model_parse(const uint8_t* bytes, size_t length,
                        qx_dust_model* model, ft_err* error) {
  memset(model, 0, sizeof *model);
  if(length < HEADER_BYTES || memcmp(bytes, "FTDM", 4) != 0)
    return ft_fail(error, "dust.bin: not a dust network");
  uint32_t version = ft_read_little_endian32(bytes + 4);
  if(version != MODEL_VERSION) {
    return ft_fail(error, "dust.bin: version %u, this page reads %d",
                   (unsigned)version, MODEL_VERSION);
  }
  uint32_t count = ft_read_little_endian32(bytes + 8);
  conv_place* places = NULL;
  if(find_convs(bytes, length, count, &places, error) != 0 ||
     check_shapes(places, count, model, error) != 0) {
    free(places);
    return -1;
  }
  qx_dust_model_place(model->widths, model);
  size_t used = model->data_count;
  model->data = calloc(used > 0 ? used : 1, sizeof *model->data);
  if(model->data == NULL) {
    free(places);
    model->data_count = 0;
    return ft_fail(error, "out of memory");
  }
  pack_weights(bytes, places, model);
  free(places);
  return 0;
}

void qx_dust_model_place(const uint32_t widths[QX_DUST_LEVELS],
                         qx_dust_model* model) {
  /* memmove: widths may be model's own */
  memmove(model->widths, widths, sizeof model->widths);
  make_shapes(model->widths, model->shapes);
  size_t used = 0;
  for(size_t n = 0; n < QX_DUST_CONVS; n++) {
    const qx_dust_shape* shape = &model->shapes[n];
    model->weights_at[n] = (uint32_t)used;
    used += round_to_four(
      (size_t)shape->out * shape->in * shape->kernel * shape->kernel);
    model->biases_at[n] = (uint32_t)used;
    used += round_to_four(shape->out);
  }
  model->data_count = used;
}

void qx_dust_blur_taps(qx_dust_taps taps[QX_DUST_BLURS]) {
  double kernel[64];
  uint32_t at = 0;
  for(int blur = 0; blur < QX_DUST_BLURS; blur++) {
    /* safe: a kernel has at most 64 taps */
    uint32_t count = (uint32_t)qx_dust_gauss(BLURS[blur].sigma, kernel, 64);
    taps[blur].at = at;
    taps[blur].radius = count >> 1;
    at += count;
  }
}

void qx_dust_model_free(qx_dust_model* model) {
  free(model->data);
  model->data = NULL;
  model->data_count = 0;
}

size_t qx_dust_gauss(double sigma, double* taps, size_t room) {
  /* JS's Math.round (half up), then | 1: an odd size */
  long size = (long)floor(sigma * 8 + 1 + 0.5) | 1;
  long radius = size >> 1;
  size_t count = (size_t)(2 * radius + 1);
  if(count > room) return 0;
  double sum = 0;
  for(long i = -radius; i <= radius; i++) {
    double tap = exp((-(double)i * (double)i) / (2 * sigma * sigma));
    taps[i + radius] = tap;
  }
  /* summed in order, as the page's reduce */
  for(size_t i = 0; i < count; i++) sum += taps[i];
  for(size_t i = 0; i < count; i++) taps[i] /= sum;
  return count;
}

uint32_t qx_dust_ellipse(int32_t r) {
  /* the page's sum is 0/0 for r = 0: no bits */
  if(r <= 0) return 0;
  uint32_t bits = 0;
  int32_t side = 2 * r + 1;
  for(int32_t y = 0; y < side; y++) {
    int32_t dy = y - r;
    double half = (double)r * sqrt((double)(r * r - dy * dy) / (r * r));
    int32_t dx = (int32_t)floor(half + 0.5);
    int32_t from = r - dx > 0 ? r - dx : 0;
    int32_t to = r + dx + 1 < side ? r + dx + 1 : side;
    for(int32_t x = from; x < to; x++) bits |= 1u << (y * side + x);
  }
  return bits;
}

/* the layout's JSON onto buffer */
static void write_layout(const qx_dust_model* model, ft_text_buffer* buffer) {
  ft_append_text(buffer, "{\"widths\":[");
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    ft_append_format(buffer, "%s%u", k ? "," : "", (unsigned)model->widths[k]);
  }
  ft_append_text(buffer, "],\"shapes\":[");
  for(int n = 0; n < QX_DUST_CONVS; n++) {
    const qx_dust_shape* s = &model->shapes[n];
    ft_append_format(buffer, "%s[%u,%u,%u]", n ? "," : "", (unsigned)s->out,
                     (unsigned)s->in, (unsigned)s->kernel);
  }
  ft_append_text(buffer, "],\"at\":[");
  for(int n = 0; n < QX_DUST_CONVS; n++) {
    ft_append_format(buffer, "%s{\"w\":%u,\"b\":%u}", n ? "," : "",
                     (unsigned)model->weights_at[n],
                     (unsigned)model->biases_at[n]);
  }
  ft_append_text(buffer, "],\"kernels\":[");
  /* each blur's taps (the widest, sigma 4: 33) */
  double taps[64];
  size_t at = 0;
  char k0[256];
  ft_text_buffer starts = {k0, sizeof k0, 0};
  for(size_t b = 0; b < sizeof BLURS / sizeof BLURS[0]; b++) {
    size_t count = qx_dust_gauss(BLURS[b].sigma, taps, 64);
    for(size_t i = 0; i < count; i++) {
      ft_append_format(buffer, "%s%.17g", at + i ? "," : "", taps[i]);
    }
    ft_append_format(&starts, "%s\"%s\":{\"at\":%zu,\"r\":%zu}", b ? "," : "",
                     BLURS[b].name, at, count >> 1);
    at += count;
  }
  ft_append_format(buffer, "],\"k0\":{%s},\"ellipse\":[%u,%u,%u]}", k0,
                   (unsigned)qx_dust_ellipse(0), (unsigned)qx_dust_ellipse(1),
                   (unsigned)qx_dust_ellipse(2));
}

char* qx_dust_model_layout(const qx_dust_model* model) {
  /* written twice: once to count the bytes, once into a text that size */
  ft_text_buffer count = {NULL, 0, 0};
  write_layout(model, &count);
  char* text = malloc(count.length + 1);
  if(text == NULL) return NULL;
  ft_text_buffer fill = {text, count.length + 1, 0};
  write_layout(model, &fill);
  return text;
}
