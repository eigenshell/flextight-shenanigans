/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_LOG_H
#define QX_LOG_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_out.h"

int32_t qx_log_read(const uint8_t* bytes, size_t length, qx_out* json_lines,
                    ft_err* error);

int32_t qx_log_index(const uint8_t* bytes, size_t length, qx_out* json,
                     ft_err* error);

#endif
