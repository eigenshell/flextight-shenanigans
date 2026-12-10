/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_CLIENT_H
#define QX_CLI_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_address.h"
#include "qx_cli_connection.h"
#include "qx_cli_http.h"
#include "qx_cli_trust.h"

#define QX_CLI_REPLY_BYTES_MAX (4 * 1024 * 1024)
#define QX_CLI_TOKEN_BYTES 64
#define QX_CLI_REQUEST_BODY_BYTES_MAX (1024 * 1024)

typedef void qx_cli_notice_function(void* context, const char* notice);

typedef struct qx_cli_client {
  qx_cli_address address;
  char trust_path[QX_CLI_TRUST_PATH_BYTES];
  char pinned_or_empty[QX_CLI_FINGERPRINT_BYTES];
  qx_cli_stop_flag* stop_or_null;
  qx_cli_notice_function* on_notice;
  void* notice_context;
  qx_cli_connection connection;
  bool is_certificate_said;
} qx_cli_client;

typedef struct qx_cli_reply {
  int32_t status_code;
  char* body;
  size_t body_length;
} qx_cli_reply;

typedef enum qx_cli_exchange {
  QX_CLI_EXCHANGED,
  QX_CLI_REFUSED,
  QX_CLI_UNREACHABLE,
  QX_CLI_STOPPED
} qx_cli_exchange;

qx_cli_exchange qx_cli_client_request(qx_cli_client* client, const char* method,
                                      const char* path,
                                      const char* token_or_empty,
                                      qx_cli_reply* reply, ft_err* error);

qx_cli_exchange qx_cli_client_send(qx_cli_client* client, const char* method,
                                   const char* path, const char* token_or_empty,
                                   const char* json_body, qx_cli_reply* reply,
                                   ft_err* error);

qx_cli_exchange qx_cli_client_send_bytes(qx_cli_client* client,
                                         const char* method, const char* path,
                                         const char* token_or_empty,
                                         const uint8_t* body_bytes,
                                         size_t body_length,
                                         qx_cli_reply* reply, ft_err* error);

qx_cli_exchange qx_cli_client_open(qx_cli_client* client, ft_err* error);

qx_cli_exchange qx_cli_client_stream(qx_cli_client* client, const char* path,
                                     uint32_t idle_timeout_ms,
                                     qx_cli_http_body_function* on_body,
                                     void* body_context, ft_err* error);

void qx_cli_reply_free(qx_cli_reply* reply);

void qx_cli_client_close(qx_cli_client* client);

#endif
