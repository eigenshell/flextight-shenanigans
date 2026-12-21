/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_WINDOW_H
#define QX_CLI_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_client.h"
#include "qx_cli_command.h"
#include "qx_cli_connection.h"

typedef struct qx_cli_window_options {
  int32_t x_um;
  int32_t y_um;
  int32_t w_um;
  int32_t h_um;
  int32_t ppi;
  int32_t bin;
  const char* holder;
  bool is_spool_kept;
  bool is_json;
  bool is_take_over;
  qx_cli_stop_flag* stop;
} qx_cli_window_options;

int32_t qx_cli_window_read(const char* window_text, const char* ppi_text,
                           const char* bin_text_or_null,
                           qx_cli_window_options* options, ft_err* error);

qx_cli_exit qx_cli_window(qx_cli_client* client,
                          const qx_cli_window_options* options);

#endif
