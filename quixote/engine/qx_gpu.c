/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The page's GPU step (ftweb.wasm only): libft calls it by its libft
 * name, the page's worker runs it on the GPU (quixote/www/gpu.js) and the
 * engine waits for it (JSPI). ftweb.wasm has no CPU copy: libft's own
 * functions are renamed away when the engine is built for the page
 * (Makefile). Native builds and ftdev.wasm keep libft's.
 *
 * Here: ft_nr.h's sensor noise reduction (the engine works out every
 * number the GPU needs as ft_nr.c does: the thresholds and the floored
 * offsets; the GPU does the pixels), and its scratch: none, the GPU keeps
 * its own planes. The grain reduction has no GPU step: nothing in the
 * page calls it, so ftweb.wasm has none. */
#include <stddef.h>
#include <stdint.h>

#include "ft_atrous.h"
#include "ft_nr.h"

#define QX_GPU_IMPORT(name) \
  __attribute__((import_module("qx_gpu"), import_name(name)))

/* the smallest offset the transform takes (ft_nr.c MIN_OFFSET) */
#define MIN_OFFSET 1e-30

/* What gpu.js reads (readSettings): its byte offsets are these fields'. */
typedef struct qx_gpu_noise {
  /* the profile's S and O per channel, O floored */
  float slope[3];
  float offset[3];
  /* the shrink thresholds of Y, C1 and C2, scale by scale */
  float thresholds[3][FT_ATROUS_SCALES];
} qx_gpu_noise;
/* (C99 has no static assert: a negative array size fails the build) */
typedef char
  qx_gpu_noise_layout_is_gpu_js[offsetof(qx_gpu_noise, offset) == 12 &&
                                    offsetof(qx_gpu_noise, thresholds) == 24
                                  ? 1
                                  : -1];

/* the worker's noise reduction (gpu.js reduceNoise), in place on RGB
 * floats; throws without a GPU */
QX_GPU_IMPORT("reduce_noise")
void qx_gpu_reduce_noise(float* pixels, uint32_t width, uint32_t height,
                         const qx_gpu_noise* noise);

/* the thresholds of one plane: k x sigma x F_j x the default weights,
 * as ft_atrous.c works them out */
static void set_thresholds(float thresholds[FT_ATROUS_SCALES], double k,
                           double sigma) {
  for(uint32_t scale = 0; scale < FT_ATROUS_SCALES; scale++) {
    thresholds[scale] = (float)(k *
                                sigma *
                                FT_ATROUS_NOISE_STD[scale] *
                                FT_ATROUS_DEFAULT_WEIGHTS[scale]);
  }
}

size_t ft_get_noise_reduction_scratch_bytes(uint32_t width, uint32_t height) {
  (void)width;
  (void)height;
  return 0;
}

void ft_reduce_sensor_noise(float* pixels, uint32_t width, uint32_t height,
                            const double profile[6], double k, double k_chroma,
                            void* scratch) {
  (void)scratch;
  if(!(k > 0) && !(k_chroma > 0)) return;
  if(width < FT_ATROUS_MIN_SIDE || height < FT_ATROUS_MIN_SIDE) return;
  qx_gpu_noise noise;
  for(uint32_t channel = 0; channel < 3; channel++) {
    double offset = profile[2 * channel + 1];
    noise.slope[channel] = (float)profile[2 * channel];
    noise.offset[channel] = (float)(offset < MIN_OFFSET ? MIN_OFFSET : offset);
  }
  /* sigma 1: the transform made the noise unit */
  set_thresholds(noise.thresholds[0], k, 1);
  set_thresholds(noise.thresholds[1], k_chroma, 1);
  set_thresholds(noise.thresholds[2], k_chroma, 1);
  qx_gpu_reduce_noise(pixels, width, height, &noise);
}
