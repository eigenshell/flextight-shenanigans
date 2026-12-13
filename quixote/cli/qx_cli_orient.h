/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_ORIENT_H
#define QX_CLI_ORIENT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"

#define QX_CLI_ORIENT_BIN_VARIABLE "QX_ORIENT_BIN"

bool qx_cli_orient_open(ftw* engine);

int32_t qx_cli_orient_turn_new_frames(ftw* engine, const int* frames,
                                      int32_t count);

int32_t qx_cli_orient_preview_of_a_new_scan(ftw* engine, const char* scan_json,
                                            const char* preview_header,
                                            char** sync_change_or_null);

#endif
