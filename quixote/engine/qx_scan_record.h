/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_SCAN_RECORD_H
#define QX_SCAN_RECORD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

char* qx_scan_record_new(const char* args_json, size_t args_json_length_bytes,
                         const char* libft_version, ft_err* error);

char* qx_scan_record_change(const char* frames_json,
                            size_t frames_json_length_bytes,
                            const char* change_json,
                            size_t change_json_length_bytes, ft_err* error);

char* qx_scan_record_out(const char* args_json, size_t args_json_length_bytes,
                         ft_err* error);

char* qx_scan_record_decode(const char* frames_json,
                            size_t frames_json_length_bytes, ft_err* error);

typedef struct qx_scan_record_print_frame {
  int32_t frame_number;
  bool has_clicks;
  int32_t cmyd_clicks[4];
  int32_t tone[4];
  bool has_rotate;
  int32_t rotate_degrees;
  char* name;
  char* paper_or_null_when_missing;
} qx_scan_record_print_frame;

typedef struct qx_scan_record_print {
  char* stock;
  char* paper_or_null_for_stock_print;
  qx_scan_record_print_frame* frames;
  size_t frame_count;
} qx_scan_record_print;

int qx_scan_record_print_read(const char* record_json,
                              size_t record_json_length_bytes,
                              qx_scan_record_print* print, ft_err* error);

void qx_scan_record_print_free(qx_scan_record_print* print);

#endif
