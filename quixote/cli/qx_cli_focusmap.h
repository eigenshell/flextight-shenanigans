/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_FOCUSMAP_H
#define QX_CLI_FOCUSMAP_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_client.h"
#include "qx_cli_command.h"

typedef enum qx_cli_focusmap_action {
  QX_CLI_FOCUSMAP_GET,
  QX_CLI_FOCUSMAP_PUT
} qx_cli_focusmap_action;

typedef struct qx_cli_focusmap_options {
  qx_cli_focusmap_action action;
  const char* file_or_null;
  bool is_take_over;
  bool is_json;
} qx_cli_focusmap_options;

int32_t qx_cli_focusmap_boot(qx_cli_client* client, const char* token,
                             ftw* engine, ft_err* error);

void qx_cli_focusmap_put_line(qx_cli_client* client, const char* token,
                              const char* line);

qx_cli_exit qx_cli_focusmap(qx_cli_client* client,
                            const qx_cli_focusmap_options* options);

#endif
