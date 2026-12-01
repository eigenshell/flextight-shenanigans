/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_dust_model: the dust network's file (quixote/www/dust.bin, a U-Net
 * trained on dusty 6300 ppi colour scans) checked and laid out as the
 * page's WebGPU shaders read it (quixote/www/dust.js runs it): the file
 * pinned by its SHA-256, its convs read and checked against the U-Net's
 * shape, their weights packed, and the blurs' Gaussian kernels and the
 * repair's ellipse masks.
 *
 * dust.bin: "FTDM", u32 version 2, u32 count, then per conv u32 out, in,
 * kernel, a float32 scale per output, its weights [out][in][ky][kx] as
 * int8 (weight = int8 x its output's scale; BatchNorm folded in), its
 * float32 biases; all little-endian. */
#ifndef QX_DUST_MODEL_H
#define QX_DUST_MODEL_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* the one network the page was measured with: another file is refused */
#define QX_DUST_SHA256 \
  "da6f2597ce037fc298a0faf2876ff5664321f0ae20d001c6294c30bb57e2b7df"
/* the network's levels (4 halvings) */
#define QX_DUST_LEVELS 5
/* the input planes: each colour's density, its blurred copy, the scale */
#define QX_DUST_PLANES 7
/* its convs: two per level down, two per level up, the last 1x1 */
#define QX_DUST_CONVS (2 * QX_DUST_LEVELS + 2 * (QX_DUST_LEVELS - 1) + 1)

/* one conv's shape: outputs, inputs, kernel side */
typedef struct qx_dust_shape {
  uint32_t out;
  uint32_t in;
  uint32_t kernel;
} qx_dust_shape;

/* The network laid out for the shaders. */
typedef struct qx_dust_model {
  /* channels per level (each a multiple of 16: the conv shader's
   * outputs per thread) */
  uint32_t widths[QX_DUST_LEVELS];
  /* each conv's shape: down 0..4, up 3..0, the last 1x1 */
  qx_dust_shape shapes[QX_DUST_CONVS];
  /* where each conv's weights and biases start in data (floats, each a
   * multiple of 4) */
  uint32_t weights_at[QX_DUST_CONVS];
  uint32_t biases_at[QX_DUST_CONVS];
  /* the weights as the shaders read them: each 3x3 conv [in][ky*3+kx]
   * [out] then its biases, the last (1x1) conv [out][in] then its 3
   * biases (malloc'd: qx_dust_model_free) */
  float* data;
  /* floats in data */
  size_t data_count;
} qx_dust_model;

/* Read dust.bin's bytes (length of them) into model. Returns 0, or -1
 * with error saying why the file is refused ("dust.bin: ends early",
 * "dust.bin is not the dust network this page was measured with (SHA-256
 * ...)", ...) or that memory ran out; model is then empty. */
int qx_dust_model_read(const uint8_t* bytes, size_t length,
                       qx_dust_model* model, ft_err* error);

/* qx_dust_model_read without the pin: the file's own checks and the
 * layout (its tests reach the refusals a pinned file never meets). */
int qx_dust_model_parse(const uint8_t* bytes, size_t length,
                        qx_dust_model* model, ft_err* error);

/* The convs of a U-Net of widths (channels per level) and where their
 * weights and biases start in data: model's widths, shapes, weights_at,
 * biases_at and data_count (data itself is left as it is). The page's
 * plans (qx_dust_plan.c) read these without the file. */
void qx_dust_model_place(const uint32_t widths[QX_DUST_LEVELS],
                         qx_dust_model* model);

/* the blurs, in the order of the layout's kernels */
typedef enum qx_dust_blur {
  /* the network input's blurred copy */
  QX_DUST_BLUR_INPUT,
  /* the repair gate's soft edge */
  QX_DUST_BLUR_GATE,
  /* the colour weight's edge */
  QX_DUST_BLUR_WEIGHT,
  /* the colour smoothing */
  QX_DUST_BLUR_COLOUR,
  /* how many */
  QX_DUST_BLURS
} qx_dust_blur;

/* one blur's taps among the layout's kernels */
typedef struct qx_dust_taps {
  /* its first tap */
  uint32_t at;
  /* its radius: 2 radius + 1 taps */
  uint32_t radius;
} qx_dust_taps;

/* Each blur's place in the layout's kernels (its "k0"). */
void qx_dust_blur_taps(qx_dust_taps taps[QX_DUST_BLURS]);

/* Free model's data; an empty model: nothing. */
void qx_dust_model_free(qx_dust_model* model);

/* The model's layout as the page reads it -> a new JSON text (malloc'd:
 * free it; NULL when memory ran out): {"widths", "shapes": [[out, in,
 * kernel]...], "at": [{"w", "b"}...] (float offsets), "kernels": every
 * blur's taps one after another, "k0": {"input", "gate", "weight",
 * "colour"} each {"at", "r"} (its first tap, its radius), "ellipse":
 * [bits of r = 0, 1, 2]}. */
char* qx_dust_model_layout(const qx_dust_model* model);

/* A Gaussian kernel as OpenCV makes it for a float image (ksize
 * round(8 sigma + 1) | 1, normalised): its taps into taps (room for
 * room); returns how many (2 radius + 1), or 0 when they do not fit. */
size_t qx_dust_gauss(double sigma, double* taps, size_t room);

/* OpenCV's MORPH_ELLIPSE of (2r + 1) x (2r + 1) as bits, row by row (bit
 * y (2r + 1) + x); r from 0 to 2 (25 bits). */
uint32_t qx_dust_ellipse(int32_t r);

#endif
