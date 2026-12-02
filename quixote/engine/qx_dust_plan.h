/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_DUST_PLAN_H
#define QX_DUST_PLAN_H

#include <stdint.h>

#include "ft.h"
#include "qx_dust_model.h"

#define QX_DUST_TILE_SIDE_PIXELS 512
#define QX_DUST_TILE_CONTEXT_PIXELS 48
#define QX_DUST_REPAIR_REACH_ROWS 32
#define QX_DUST_SUB_BAND_ROWS 128
#define QX_DUST_SMALLEST_FRAME_SIDE_PIXELS 64

double qx_dust_measured_ppi_for_a_look(double scan_ppi, double wanted_ppi);

int qx_dust_plan_check(int32_t frame_columns, int32_t frame_rows,
                       double scan_ppi, ft_err* error);

char* qx_dust_plan(int32_t frame_columns, int32_t frame_rows, double scan_ppi,
                   const uint32_t channels_per_level[QX_DUST_LEVELS],
                   ft_err* error);

#endif
