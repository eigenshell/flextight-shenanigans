/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_LOOK_H
#define QX_CLI_LOOK_H

#include <stdbool.h>
#include <stdint.h>

#include "qx_cli_command.h"
#include "qx_cli_print.h"

typedef struct qx_cli_look_options {
  const char* library_folder;
  const char* scan_id;
  int32_t frame;
  qx_cli_print_settings settings;
  const char* noise_reduction_or_null;
  bool is_reset;
  const char* compare_folder_or_null;
  bool is_json;
} qx_cli_look_options;

qx_cli_exit qx_cli_look(const qx_cli_look_options* options);

#endif
