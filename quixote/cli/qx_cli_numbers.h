/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_NUMBERS_H
#define QX_CLI_NUMBERS_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_scan_file.h"

int32_t qx_cli_numbers_save_before_the_files(qx_cli_scan_file* scan,
                                             const int32_t* frames,
                                             uint32_t count, ft_err* error);

int32_t qx_cli_numbers_give_back_if_nothing_kept(qx_cli_scan_file* scan,
                                                 int32_t n, bool* is_given_back,
                                                 ft_err* error);

#endif
