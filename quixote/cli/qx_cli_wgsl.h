/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_WGSL_H
#define QX_CLI_WGSL_H

#include <stdint.h>

typedef struct qx_cli_wgsl {
  const char* pipeline_name;
  const char* source_without_its_license_line;
} qx_cli_wgsl;

extern const qx_cli_wgsl qx_cli_wgsl_files[];
extern const uint32_t qx_cli_wgsl_file_count;

#endif
