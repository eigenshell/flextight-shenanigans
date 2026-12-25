/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DARK_H
#define QX_CLI_DARK_H

#include "ftweb.h"
#include "qx_cli_client.h"

void qx_cli_dark_store_what_the_scans_showed(qx_cli_client* client,
                                             const char* token, ftw* engine);

#endif
