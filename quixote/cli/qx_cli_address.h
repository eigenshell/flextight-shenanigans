/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_ADDRESS_H
#define QX_CLI_ADDRESS_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"

#define QX_CLI_HOST_BYTES 256
#define QX_CLI_PORT_BYTES 8
#define QX_CLI_AUTHORITY_BYTES (QX_CLI_HOST_BYTES + QX_CLI_PORT_BYTES + 3)

typedef struct qx_cli_address {
  bool is_tls;
  char host[QX_CLI_HOST_BYTES];
  char port[QX_CLI_PORT_BYTES];
  char authority[QX_CLI_AUTHORITY_BYTES];
} qx_cli_address;

int32_t qx_cli_address_parse(const char* url, qx_cli_address* address,
                             ft_err* error);

#endif
