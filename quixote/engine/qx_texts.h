/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_TEXTS_H
#define QX_TEXTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

enum qx_texts_clock_field {
  QX_TEXTS_CLOCK_YEAR,
  QX_TEXTS_CLOCK_MONTH_FROM_1,
  QX_TEXTS_CLOCK_DAY,
  QX_TEXTS_CLOCK_HOURS,
  QX_TEXTS_CLOCK_MINUTES,
  QX_TEXTS_CLOCK_SECONDS,
  QX_TEXTS_CLOCK_FIELDS
};

int32_t qx_texts_dng(const char* words_json, size_t words_length_bytes,
                     const int32_t* page_local_clock, size_t clock_field_count,
                     char** new_json_text, ft_err* error);

int32_t qx_texts_day(const int32_t* page_local_clock, size_t clock_field_count,
                     ft_err* error);

int32_t qx_texts_edge(const char* task_name, const char* edge_result_json,
                      size_t edge_result_length_bytes, char** new_json_text,
                      ft_err* error);

int32_t qx_texts_calibration(const char* calibration_result_json,
                             size_t calibration_result_length_bytes,
                             bool is_no_peak_inside_probe_reach,
                             char** new_text, ft_err* error);

int32_t qx_texts_redetect(const char* redetect_result_json,
                          size_t redetect_result_length_bytes, char** new_text,
                          ft_err* error);

int32_t qx_texts_focusmap_warning(const char* load_error_or_null,
                                  const char* unknown_holder_keys_json,
                                  size_t unknown_holder_keys_length_bytes,
                                  const char* sancho_focusmap_status_json,
                                  size_t sancho_focusmap_status_length_bytes,
                                  char** new_text, ft_err* error);

bool qx_texts_find_holder_code(const char* end_record_text,
                               size_t end_record_length_bytes,
                               size_t* code_start, size_t* code_length_bytes);

bool qx_texts_find_holder(const char* end_record_text, size_t length,
                          size_t* start, size_t* id_length);

int32_t qx_texts_resolutions(const char* resolutions_json,
                             size_t resolutions_length_bytes,
                             const char* why_dmax_unmeasured_or_empty,
                             char** new_json_text, ft_err* error);

#endif
