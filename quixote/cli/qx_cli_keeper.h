/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_KEEPER_H
#define QX_CLI_KEEPER_H

#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_client.h"

#define QX_CLI_KEEPER_PATH_BYTES (64 + QX_CLI_TOKEN_BYTES)

typedef struct qx_cli_keeper {
  qx_cli_client client;
  char events_path[QX_CLI_KEEPER_PATH_BYTES];
  volatile sig_atomic_t is_stop_asked;
  pthread_t thread;
  bool is_running;
} qx_cli_keeper;

int32_t qx_cli_keeper_start(qx_cli_keeper* keeper,
                            const qx_cli_client* controller, const char* token,
                            ft_err* error);

void qx_cli_keeper_stop(qx_cli_keeper* keeper);

#endif
