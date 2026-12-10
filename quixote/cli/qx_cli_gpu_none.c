/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_gpu.h"

int32_t qx_cli_gpu_open_for_dust(
  char adapter_name[QX_CLI_GPU_ADAPTER_NAME_BYTES], ft_err* error) {
  adapter_name[0] = '\0';
  return ft_fail(error,
                 "dust removal needs the GPU and this qx was built without "
                 "wgpu-native: make qx WGPU_NATIVE_DIR=<its release folder> "
                 "(qx's README, \"Dust removal\")");
}

const char* qx_cli_gpu_failure_or_empty(void) { return ""; }

void qx_cli_gpu_close(void) {}
