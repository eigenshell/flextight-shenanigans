/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_DUST_H
#define QX_DUST_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_dust_model.h"
#include "qx_out.h"

#define QX_DUST_TILE_SIDE_PIXELS 512
#define QX_DUST_TILE_CONTEXT_PIXELS 48
#define QX_DUST_REPAIR_REACH_ROWS 32
#define QX_DUST_SUB_BAND_ROWS 128
#define QX_DUST_SMALLEST_FRAME_SIDE_PIXELS 64

typedef struct qx_dust_network {
  qx_dust_model shapes_without_weights;
  qx_dust_kernel_span blur_kernels[QX_DUST_BLUR_COUNT];
  uint32_t ellipse_bits_by_radius[3];
  uint32_t weights_buffer;
  uint32_t kernels_buffer;
} qx_dust_network;

typedef struct qx_dust qx_dust;

double qx_dust_measured_ppi_for_a_look(double scan_ppi, double wanted_ppi);

int qx_dust_check(int32_t frame_columns, int32_t frame_rows, double scan_ppi,
                  ft_err* error);

int qx_dust_network_open(const uint8_t* dust_bin, size_t length_bytes,
                         qx_dust_network* network, ft_err* error);

void qx_dust_network_close(qx_dust_network* network);

qx_dust* qx_dust_begin(const qx_dust_network* network, int32_t frame_columns,
                       int32_t frame_rows, double scan_ppi, ft_err* error);

int qx_dust_push(qx_dust* dust, const uint8_t* little_endian_rgb16_rows,
                 size_t length_bytes, qx_out* finished_rows, ft_err* error);

int qx_dust_end(const qx_dust* dust, ft_err* error);

void qx_dust_free(qx_dust* dust);

#endif
