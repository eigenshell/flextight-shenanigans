/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DUST_WGSL_H
#define QX_CLI_DUST_WGSL_H

#include <stdint.h>

typedef struct qx_cli_dust_wgsl {
  const char* pipeline_name;
  const char* source_without_its_license_line;
} qx_cli_dust_wgsl;

extern const qx_cli_dust_wgsl qx_cli_dust_wgsl_files[];
extern const uint32_t qx_cli_dust_wgsl_file_count;

#endif
