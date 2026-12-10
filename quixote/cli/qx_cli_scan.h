/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_SCAN_H
#define QX_CLI_SCAN_H

#include <stdbool.h>
#include <stdint.h>

#include "qx_cli_client.h"
#include "qx_cli_command.h"
#include "qx_cli_connection.h"

typedef struct qx_cli_scan_options {
  const char* library_folder;
  const char* holder;
  const char* emulsion;
  double ppi;
  bool is_preview_only;
  const char* frames_or_null_for_all;
  const char* job_file_or_null;
  bool is_fastest;
  bool is_probe_on;
  bool is_dust_removed;
  bool is_jpeg;
  bool is_spool_kept;
  bool is_json;
  bool is_take_over;
  uint32_t test_engine_stall_ms;
  uint32_t test_reader_stall_ms;
  qx_cli_stop_flag* stop;
} qx_cli_scan_options;

qx_cli_exit qx_cli_scan(qx_cli_client* client,
                        const qx_cli_scan_options* options);

#endif
