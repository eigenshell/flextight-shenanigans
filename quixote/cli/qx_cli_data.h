/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DATA_H
#define QX_CLI_DATA_H

#include <stdint.h>

#include "ft.h"
#include "qx_cli_client.h"
#include "qx_cli_spool.h"

#define QX_CLI_DATA_CLOSE_RECORDS_GONE 4410

typedef enum qx_cli_data_outcome {
  QX_CLI_DATA_ENDED,
  QX_CLI_DATA_RECORDS_GONE,
  QX_CLI_DATA_GAP,
  QX_CLI_DATA_CLOSED,
  QX_CLI_DATA_LOST,
  QX_CLI_DATA_SPOOL_FAILED,
  QX_CLI_DATA_STOPPED
} qx_cli_data_outcome;

typedef struct qx_cli_data_task {
  qx_cli_client* client;
  const char* token;
  uint32_t task_id;
  qx_cli_spool* spool;
  uint32_t test_stall_before_the_first_image_ack_ms;
} qx_cli_data_task;

qx_cli_data_outcome qx_cli_data_read_task(const qx_cli_data_task* task,
                                          ft_err* error);

#endif
