/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DMAX_H
#define QX_CLI_DMAX_H

#include "ftweb.h"
#include "qx_cli_client.h"
#include "qx_cli_part.h"

void qx_cli_dmax_measure_fresh(qx_cli_client* client, const char* token,
                               ftw* engine, const qx_cli_parts* parts,
                               const qx_cli_part* part, const char* strip);

#endif
