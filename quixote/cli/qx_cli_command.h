/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_COMMAND_H
#define QX_CLI_COMMAND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_client.h"
#include "qx_cli_session.h"
#include "qx_json.h"

typedef enum qx_cli_exit {
  QX_CLI_EXIT_OK = 0,
  QX_CLI_EXIT_FAILED = 1,
  QX_CLI_EXIT_BAD_COMMAND_LINE = 2,
  QX_CLI_EXIT_SESSION_REFUSED = 3,
  QX_CLI_EXIT_UNREACHABLE = 4
} qx_cli_exit;

typedef enum qx_cli_field_kind {
  QX_CLI_FIELD_TEXT,
  QX_CLI_FIELD_NUMBER,
  QX_CLI_FIELD_JSON
} qx_cli_field_kind;

typedef struct qx_cli_json_field {
  const char* key;
  qx_cli_field_kind kind;
  const char* text;
  double number;
  const qx_json* value;
} qx_cli_json_field;

void qx_cli_print_json_line(const char* event, const qx_cli_json_field* fields,
                            size_t field_count);

const char* qx_cli_text_member_or_empty(const qx_json* object, const char* key);

double qx_cli_number_member_or_zero(const qx_json* object, const char* key);

qx_cli_exit qx_cli_exit_for_exchange(qx_cli_exchange exchange,
                                     const ft_err* error);

qx_cli_exit qx_cli_say_unexpected_reply(const char* request,
                                        const qx_cli_reply* reply);

char* qx_cli_read_text_file_or_null(const char* path, ft_err* error);

qx_cli_exit qx_cli_claim_control(qx_cli_client* client, bool is_take_over,
                                 qx_cli_session* session);

void qx_cli_release_control(qx_cli_client* client, qx_cli_session* session);

#endif
