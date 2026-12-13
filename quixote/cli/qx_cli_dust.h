/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DUST_H
#define QX_CLI_DUST_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_gpu.h"

#define QX_CLI_DUST_BIN_VARIABLE "QX_DUST_BIN"
#define QX_CLI_DUST_NO_FRAME 0

typedef struct qx_cli_dust {
  ftw* engine;
  int32_t handle;
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES];
} qx_cli_dust;

int32_t qx_cli_dust_open_the_gpu(
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES], ft_err* error);

int32_t qx_cli_dust_begin(qx_cli_dust* dust, ftw* engine, int32_t columns,
                          int32_t rows, double ppi, ft_err* error);

int32_t qx_cli_dust_push(qx_cli_dust* dust, const uint8_t* rgb16_rows,
                         size_t length_bytes, const uint8_t** cleaned_rows,
                         size_t* cleaned_bytes, ft_err* error);

int32_t qx_cli_dust_end(qx_cli_dust* dust, ft_err* error);

void qx_cli_dust_free(qx_cli_dust* dust);

#endif
