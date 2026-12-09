/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_REPLAY_H
#define QX_CLI_REPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_connection.h"
#include "qx_cli_record.h"
#include "qx_cli_spool.h"

typedef enum qx_cli_replay_step {
  QX_CLI_REPLAY_MORE,
  QX_CLI_REPLAY_ENOUGH,
  QX_CLI_REPLAY_BROKEN
} qx_cli_replay_step;

typedef enum qx_cli_replay_outcome {
  QX_CLI_REPLAY_DONE,
  QX_CLI_REPLAY_RAN_OUT,
  QX_CLI_REPLAY_STOPPED,
  QX_CLI_REPLAY_FAILED
} qx_cli_replay_outcome;

typedef qx_cli_replay_step qx_cli_replay_take(void* context,
                                              const qx_cli_record* record,
                                              ft_err* error);

typedef qx_cli_replay_step qx_cli_replay_caught_up(void* context,
                                                   ft_err* error);

typedef struct qx_cli_replay_source {
  qx_cli_spool* live_or_null;
  const char* path;
  qx_cli_stop_flag* stop_or_null;
  qx_cli_replay_take* take;
  qx_cli_replay_caught_up* caught_up_or_null;
  void* context;
} qx_cli_replay_source;

qx_cli_replay_outcome qx_cli_replay(const qx_cli_replay_source* source,
                                    ft_err* error);

#endif
