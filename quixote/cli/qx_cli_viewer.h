/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_VIEWER_H
#define QX_CLI_VIEWER_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_command.h"
#include "qx_json.h"

qx_json* qx_cli_viewer_read_scan(ftw* engine, const char* library_folder,
                                 const char* scan_id, ft_err* error);

qx_json* qx_cli_viewer_look(ftw* engine, const char* library_folder,
                            const char* scan_id, ft_err* error);

const qx_json* qx_cli_viewer_frame_or_null(const qx_json* scan, int32_t frame);

int32_t qx_cli_viewer_check_scan_id(const char* scan_id, ft_err* error);

qx_cli_exit qx_cli_viewer_list(const char* library_folder, bool is_json);

qx_cli_exit qx_cli_viewer_delete(const char* library_folder,
                                 const char* scan_id, bool is_json);

#endif
