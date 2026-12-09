/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_SESSION_H
#define QX_CLI_SESSION_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_client.h"

typedef enum qx_cli_claim_result {
  QX_CLI_CLAIM_GRANTED,
  QX_CLI_CLAIM_HELD,
  QX_CLI_CLAIM_BUSY,
  QX_CLI_CLAIM_FAILED,
  QX_CLI_CLAIM_UNREACHABLE
} qx_cli_claim_result;

typedef struct qx_cli_session {
  bool is_held;
  char token[QX_CLI_TOKEN_BYTES];
  uint32_t epoch;
} qx_cli_session;

qx_cli_claim_result qx_cli_session_claim(qx_cli_client* client,
                                         bool is_take_over,
                                         qx_cli_session* session,
                                         ft_err* error);

int32_t qx_cli_session_release(qx_cli_client* client, qx_cli_session* session,
                               uint32_t wait_for_the_job_to_end_ms,
                               ft_err* error);

#endif
