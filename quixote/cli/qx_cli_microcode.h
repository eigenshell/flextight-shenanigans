/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_MICROCODE_H
#define QX_CLI_MICROCODE_H

#include <stdbool.h>

#include "qx_cli_client.h"
#include "qx_cli_command.h"

typedef struct qx_cli_microcode_options {
  const char* file_path;
  bool is_take_over;
  bool is_json;
  qx_cli_stop_flag* stop;
} qx_cli_microcode_options;

qx_cli_exit qx_cli_microcode_status(qx_cli_client* client, bool is_json);

qx_cli_exit qx_cli_microcode_send(qx_cli_client* client,
                                  const qx_cli_microcode_options* options);

#endif
