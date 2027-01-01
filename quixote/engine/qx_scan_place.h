/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_SCAN_PLACE_H
#define QX_SCAN_PLACE_H

#include <stdint.h>

#include "ft.h"
#include "ft_text.h"
#include "qx_json.h"

#define QX_SCAN_PLACE_NUMBER_LIMIT 999999999
#define QX_SCAN_PLACE_MOST_FRAMES 99

int32_t qx_scan_place_write_place(const qx_json* in, ft_text_buffer* out,
                                  ft_err* error);

int32_t qx_scan_place_write_previews(const qx_json* in, ft_text_buffer* out,
                                     ft_err* error);

int32_t qx_scan_place_write_next(const qx_json* in, ft_text_buffer* out,
                                 ft_err* error);

int32_t qx_scan_place_write_first_frame(const qx_json* in, ft_text_buffer* out,
                                        ft_err* error);

int32_t qx_scan_place_write_next_number(const qx_json* in, ft_text_buffer* out,
                                        ft_err* error);

int32_t qx_scan_place_write_is_number_free(const qx_json* in,
                                           ft_text_buffer* out, ft_err* error);

int32_t qx_scan_place_write_empty(const qx_json* in, ft_text_buffer* out,
                                  ft_err* error);

#endif
