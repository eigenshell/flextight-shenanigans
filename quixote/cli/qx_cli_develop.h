/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DEVELOP_H
#define QX_CLI_DEVELOP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_command.h"
#include "qx_cli_scan_file.h"

typedef struct qx_cli_develop_options {
  const char* spool_path;
  const char* library_folder;
  const char* faulty_file_or_null;
  bool is_spool_kept;
  bool is_json;
} qx_cli_develop_options;

void qx_cli_develop_tell(bool is_json, int32_t frame, const char* text,
                         bool is_bad);

void qx_cli_develop_tell_written(bool is_json, const char* scan_folder,
                                 const char* inside_the_scan);

int32_t qx_cli_develop_keep_holders(const char* spool_path,
                                    const char* holders_json, size_t length,
                                    ft_err* error);

void qx_cli_develop_remove_spool(const char* path, bool is_kept, bool is_whole);

int32_t qx_cli_develop_read_film(qx_cli_scan_file* scan, bool* is_slide,
                                 ft_err* error);

qx_cli_exit qx_cli_develop(const qx_cli_develop_options* options);

#endif
