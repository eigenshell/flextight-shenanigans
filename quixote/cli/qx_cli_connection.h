/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_CONNECTION_H
#define QX_CLI_CONNECTION_H

#include <mbedtls/ssl.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_address.h"
#include "qx_cli_trust.h"

typedef struct qx_cli_connection {
  int32_t socket_descriptor;
  bool is_open;
  bool is_tls;
  mbedtls_ssl_context tls;
  char certificate_fingerprint[QX_CLI_FINGERPRINT_BYTES];
} qx_cli_connection;

typedef enum qx_cli_read_result {
  QX_CLI_READ_BYTES,
  QX_CLI_READ_PEER_CLOSED,
  QX_CLI_READ_STOPPED,
  QX_CLI_READ_TIMED_OUT,
  QX_CLI_READ_FAILED
} qx_cli_read_result;

typedef const volatile sig_atomic_t qx_cli_stop_flag;

bool qx_cli_is_stop_asked(qx_cli_stop_flag* stop_or_null);

void qx_cli_ask_to_stop(volatile sig_atomic_t* stop);

int32_t qx_cli_connection_open(qx_cli_connection* connection,
                               const qx_cli_address* address,
                               uint32_t timeout_ms,
                               qx_cli_stop_flag* stop_or_null, ft_err* error);

int32_t qx_cli_connection_write_all(qx_cli_connection* connection,
                                    const uint8_t* bytes, size_t length,
                                    uint32_t timeout_ms, ft_err* error);

qx_cli_read_result qx_cli_connection_read(qx_cli_connection* connection,
                                          uint8_t* buffer, size_t capacity,
                                          uint32_t idle_timeout_ms,
                                          qx_cli_stop_flag* stop_or_null,
                                          size_t* read_bytes, ft_err* error);

void qx_cli_connection_close(qx_cli_connection* connection);

#endif
