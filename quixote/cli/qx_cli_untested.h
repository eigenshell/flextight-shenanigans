/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_UNTESTED_H
#define QX_CLI_UNTESTED_H

#include <stdbool.h>

#define QX_CLI_UNTESTED_VARIABLE "QX_UNTESTED"

bool qx_cli_untested_may_run(const char* feature);

#endif
