/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_SETUP_H
#define QX_CLI_SETUP_H

#include <stdbool.h>

#include "qx_cli_client.h"
#include "qx_cli_command.h"

#define QX_CLI_SETUP_ACCESS_POINT_URL "http://192.168.4.1"

typedef struct qx_cli_setup_options {
  const char* address_option;
  const char* ssid_or_null;
  const char* password_file_or_null;
  bool is_json;
  qx_cli_stop_flag* stop;
} qx_cli_setup_options;

qx_cli_exit qx_cli_setup_wifi(qx_cli_client* client,
                              const qx_cli_setup_options* options);

#endif
