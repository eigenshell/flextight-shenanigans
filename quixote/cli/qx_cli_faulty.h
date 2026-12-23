/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_FAULTY_H
#define QX_CLI_FAULTY_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_faulty_pixels.h"
#include "qx_cli_client.h"
#include "qx_cli_command.h"

typedef enum qx_cli_faulty_action {
  QX_CLI_FAULTY_GET,
  QX_CLI_FAULTY_PUT
} qx_cli_faulty_action;

typedef struct qx_cli_faulty_options {
  qx_cli_faulty_action action;
  const char* file_or_null;
  bool is_take_over;
  bool is_json;
} qx_cli_faulty_options;

int32_t qx_cli_faulty_read_file(const char* path, ft_defects* defects_out,
                                ft_err* error);

qx_cli_exit qx_cli_faulty(qx_cli_client* client,
                          const qx_cli_faulty_options* options);

#endif
