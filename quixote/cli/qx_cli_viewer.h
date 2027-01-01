/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_VIEWER_H
#define QX_CLI_VIEWER_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_command.h"
#include "qx_cli_library.h"
#include "qx_json.h"

qx_json** qx_cli_viewer_looks_or_null(ftw* engine, const char* library_folder,
                                      const qx_cli_place* places_of_a_folder,
                                      uint32_t count, ft_err* error);

void qx_cli_viewer_free_looks(qx_json** looks, uint32_t count);

int32_t qx_cli_viewer_check_scan_name(const char* scan_name, ft_err* error);

int32_t qx_cli_viewer_find_places(ftw* engine, const char* library_folder,
                                  const char* scan_name,
                                  int32_t number_or_0_for_every_preview,
                                  int32_t* n_or_0, qx_cli_place** places,
                                  uint32_t* count, ft_err* error);

qx_cli_exit qx_cli_viewer_list(const char* library_folder, bool is_json);

qx_cli_exit qx_cli_viewer_delete(const char* library_folder, const char* folder,
                                 bool is_json);

#endif
