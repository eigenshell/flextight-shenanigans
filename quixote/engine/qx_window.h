/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_WINDOW_H
#define QX_WINDOW_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"

#define QX_WINDOW_FRAMES_MAX 32
#define QX_WINDOW_NOT_A_WINDOW_NAME (-1)
#define QX_WINDOW_BAND_LINES_TOO_FEW_TO_SCORE 16
#define QX_WINDOW_RAW_BYTES_PER_PIXEL 6

int32_t qx_window_frames_of_name(const char* name, size_t name_length,
                                 uint32_t frames[QX_WINDOW_FRAMES_MAX]);

char* qx_window(const char* call_name, const char* facts_json,
                size_t facts_json_bytes, ft_err* error);

#endif
