/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_PROBE_H
#define QX_CLI_PROBE_H

#include "ftweb.h"
#include "qx_cli_client.h"
#include "qx_cli_connection.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_spool.h"
#include "qx_cli_tasks.h"

typedef enum qx_cli_probe_outcome {
  QX_CLI_PROBE_FOCUSED,
  QX_CLI_PROBE_DROPPED,
  QX_CLI_PROBE_STOPPED
} qx_cli_probe_outcome;

typedef struct qx_cli_probe_facts {
  ftw* engine;
  qx_cli_client* client;
  const char* token;
  qx_cli_scan_file* scan;
  qx_cli_posted_task* task;
  qx_cli_spool* spool;
  qx_cli_stop_flag* stop;
} qx_cli_probe_facts;

qx_cli_probe_outcome qx_cli_probe_answer(const qx_cli_probe_facts* facts);

#endif
