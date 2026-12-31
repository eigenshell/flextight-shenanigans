/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_PART_H
#define QX_CLI_PART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_companding.h"
#include "ft_faulty_pixels.h"
#include "ftweb.h"
#include "qx_cli_record.h"

#define QX_CLI_PART_CROPS 13
#define QX_CLI_PART_WINDOW_CROP 0

typedef struct qx_cli_part {
  bool is_seen;
  char* header;
  size_t header_length;
  uint8_t* cal;
  size_t cal_length;
  size_t cal_capacity;
  uint32_t cal_from_crop;
  bool is_dark_checked;
  uint8_t* faul;
  size_t faul_length;
  bool has_faul;
  uint32_t samples_per_line;
  bool is_companded;
  uint16_t decode_table[FT_COMPANDING_CODES];
  bool has_dark_offsets;
  uint16_t dark_offsets[FT_COMPANDING_RGB_CHANNELS];
} qx_cli_part;

typedef struct qx_cli_parts {
  ftw* engine;
  bool is_dark_to_check;
  uint32_t boot;
  uint32_t task_id;
  const ft_defects* more_faulty_pixels_or_null;
  qx_cli_part parts[QX_CLI_PART_CROPS];
  int32_t current_crop;
  int32_t lines_crop;
  uint8_t* window_lines;
  size_t window_lines_length;
  size_t window_lines_capacity;
  size_t window_line_bytes;
  char* end_text;
  bool is_ended;
  bool is_failed;
  ft_err failed_why;
} qx_cli_parts;

void qx_cli_parts_begin(qx_cli_parts* parts, ftw* engine);

void qx_cli_parts_repair_too(qx_cli_parts* parts,
                             const ft_defects* more_faulty_pixels_or_null);

void qx_cli_parts_check_dark_lines_of_new_scan(qx_cli_parts* parts,
                                               uint32_t boot, uint32_t task_id);

void qx_cli_parts_keep_lines_of(qx_cli_parts* parts, int32_t crop);

bool qx_cli_parts_record_needs_lines_fed_first(const qx_cli_record* record);

int32_t qx_cli_parts_take(qx_cli_parts* parts, const qx_cli_record* record,
                          ft_err* error);

const qx_cli_part* qx_cli_parts_window_or_null(const qx_cli_parts* parts);

const qx_cli_part* qx_cli_parts_calibration_of(const qx_cli_parts* parts,
                                               const qx_cli_part* part);

void qx_cli_parts_forget_window_lines(qx_cli_parts* parts);

void qx_cli_parts_free(qx_cli_parts* parts);

#endif
