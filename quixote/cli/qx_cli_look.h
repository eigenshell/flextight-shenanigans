/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_LOOK_H
#define QX_CLI_LOOK_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_command.h"
#include "qx_cli_library.h"
#include "qx_cli_print.h"

typedef struct qx_cli_look_options {
  const char* library_folder;
  const char* scan_name;
  int32_t frame;
  qx_cli_print_settings settings;
  const char* noise_reduction_or_null;
  const char* dust_or_null;
  bool is_reset;
  const char* compare_folder_or_null;
  bool is_json;
} qx_cli_look_options;

qx_cli_exit qx_cli_look(const qx_cli_look_options* options);

int32_t qx_cli_look_keep_dust_on(ftw* engine, const char* library_folder,
                                 const qx_cli_place* place, int32_t frame,
                                 ft_err* error);

#endif
