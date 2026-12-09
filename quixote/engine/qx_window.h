/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_WINDOW_H
#define QX_WINDOW_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_focus.h"

#define QX_WINDOW_FRAMES_MAX 32
#define QX_WINDOW_NOT_A_WINDOW_NAME (-1)
#define QX_WINDOW_BAND_LINES_TOO_FEW_TO_SCORE 16
#define QX_WINDOW_RAW_BYTES_PER_PIXEL 6
#define QX_WINDOW_UM_PER_MM 1000.0

int32_t qx_window_frames_of_name(const char* name, size_t name_length,
                                 uint32_t frames[QX_WINDOW_FRAMES_MAX]);

int32_t qx_window_read_found_peak(const char* task_json, size_t task_json_bytes,
                                  int32_t date_yyyymmdd,
                                  qx_focus_peak_result* peak,
                                  ft_err* error_or_null);

char* qx_window(const char* call_name, const char* facts_json,
                size_t facts_json_bytes, ft_err* error);

#endif
