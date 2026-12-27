/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_WHITE_H
#define QX_CLI_WHITE_H

#include "ftweb.h"
#include "qx_cli_part.h"

void qx_cli_white_say_if_clipped(const char* task_name, ftw* engine,
                                 const qx_cli_parts* parts,
                                 const qx_cli_part* part);

#endif
