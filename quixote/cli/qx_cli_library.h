/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_LIBRARY_H
#define QX_CLI_LIBRARY_H

#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_json.h"

#define QX_CLI_LIBRARY_VARIABLE "QX_LIBRARY"
#define QX_CLI_LIBRARY_PATH_BYTES 1024

int32_t qx_cli_library_init(const char* folder, ftw* engine, ft_err* error);

int32_t qx_cli_library_check(const char* folder, ftw* engine, ft_err* error);

char* qx_cli_library_scan_names_json(const char* folder, ft_err* error);

qx_json* qx_cli_library_listed_names(ftw* engine, const char* folder_path,
                                     ft_err* error);

int32_t qx_cli_library_add_scan(const char* folder, const char* scan_id,
                                const char* scan_json, ft_err* error);

int32_t qx_cli_library_write_scan(const char* folder, const char* scan_id,
                                  const char* scan_json, ft_err* error);

char* qx_cli_library_read_scan(const char* folder, const char* scan_id,
                               ft_err* error);

int32_t qx_cli_library_scan_file_path(const char* folder, const char* scan_id,
                                      const char* inside_the_scan,
                                      char path[QX_CLI_LIBRARY_PATH_BYTES],
                                      ft_err* error);

#endif
