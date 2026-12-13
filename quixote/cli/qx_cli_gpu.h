/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_GPU_H
#define QX_CLI_GPU_H

#include <stdint.h>

#include "ft.h"

#define QX_CLI_GPU_ADAPTER_NAME_BYTES 256

int32_t qx_cli_gpu_open(char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES],
                        ft_err* error);

const char* qx_cli_gpu_failure_or_empty(void);

void qx_cli_gpu_close(void);

#endif
