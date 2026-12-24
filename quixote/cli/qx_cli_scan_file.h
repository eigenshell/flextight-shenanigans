/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_SCAN_FILE_H
#define QX_CLI_SCAN_FILE_H

#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_library.h"
#include "qx_json.h"
#include "qx_text.h"

typedef struct qx_cli_scan_file {
  ftw* engine;
  const char* library_folder;
  qx_cli_place place;
  qx_json* scan;
} qx_cli_scan_file;

int32_t qx_cli_scan_file_take(qx_cli_scan_file* file, ftw* engine,
                              const char* library_folder,
                              const qx_cli_place* place, const char* scan_json,
                              ft_err* error);

int32_t qx_cli_scan_file_read(qx_cli_scan_file* file, ftw* engine,
                              const char* library_folder,
                              const qx_cli_place* place, ft_err* error);

int32_t qx_cli_scan_file_set_text(qx_cli_scan_file* file, const char* key,
                                  const char* text, ft_err* error);

int32_t qx_cli_scan_file_set_json(qx_cli_scan_file* file, const char* key,
                                  const qx_json* value, ft_err* error);

const char* qx_cli_scan_file_text_or_empty(const qx_cli_scan_file* file,
                                           const char* key);

int32_t qx_cli_scan_file_change(qx_cli_scan_file* file,
                                qx_write_function* write_change,
                                const void* context, ft_err* error);

int32_t qx_cli_scan_file_save(qx_cli_scan_file* file, ft_err* error);

qx_json* qx_cli_scan_file_facts(qx_cli_scan_file* file, ft_err* error);

qx_json* qx_cli_scan_file_decode(qx_cli_scan_file* file, ft_err* error);

char* qx_cli_scan_file_text(const qx_cli_scan_file* file);

void qx_cli_scan_file_free(qx_cli_scan_file* file);

#endif
