/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_DARK_H
#define QX_DARK_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_dark_history.h"
#include "qx_out.h"

typedef struct qx_dark_calibration {
  const uint16_t* samples;
  size_t samples_bytes;
  const char* part_header;
  size_t part_header_bytes;
  const char* faulty_table;
  size_t faulty_table_bytes;
  uint32_t boot;
  uint32_t task;
  uint16_t day_since_1970_or_0;
} qx_dark_calibration;

typedef struct qx_dark_measured {
  struct qx_dark_measured* next;
  ft_dark_lines lines;
} qx_dark_measured;

typedef struct qx_dark_collector {
  qx_dark_measured* oldest_or_null;
  uint32_t count;
} qx_dark_collector;

int32_t qx_dark_collect(qx_dark_collector* collector,
                        const qx_dark_calibration* calibration, ft_err* error);

void qx_dark_forget_oldest(qx_dark_collector* collector, uint32_t count);

typedef struct qx_dark_stored {
  const uint8_t* history;
  size_t history_bytes;
  const char* faulty_list;
  size_t faulty_list_bytes;
  const char* connected_scanner_id_or_empty;
} qx_dark_stored;

int32_t qx_dark_fold_into_history(const qx_dark_collector* collector,
                                  const qx_dark_stored* stored,
                                  qx_out* history_out_empty_when_unchanged,
                                  ft_err* error);

int32_t qx_dark_write_setup_state(const qx_dark_stored* stored, qx_out* json,
                                  ft_err* error);

int32_t qx_dark_change_list(const qx_dark_stored* stored,
                            const ft_faulty_list_change* change, qx_out* text,
                            ft_err* error);

#endif
