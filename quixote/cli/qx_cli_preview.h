/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_PREVIEW_H
#define QX_CLI_PREVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_companding.h"
#include "ftweb.h"
#include "qx_cli_record.h"

#define QX_CLI_PREVIEW_CROPS 9

typedef void qx_cli_preview_frames_function(void* context,
                                            const char* sealed_json,
                                            size_t length);

typedef struct qx_cli_scan_part {
  bool is_seen;
  char* header;
  size_t header_length;
  uint8_t* cal;
  size_t cal_length;
  size_t cal_capacity;
  uint32_t cal_from_crop;
  uint8_t* faul;
  size_t faul_length;
  bool has_faul;
  uint32_t samples_per_line;
  bool is_companded;
  uint16_t decode_table[FT_COMPANDING_CODES];
  bool has_dark_offsets;
  uint16_t dark_offsets[FT_COMPANDING_RGB_CHANNELS];
} qx_cli_scan_part;

typedef struct qx_cli_preview {
  ftw* engine;
  bool is_slide;
  qx_cli_scan_part parts[QX_CLI_PREVIEW_CROPS];
  int32_t current_crop;
  bool is_stream_begun;
  uint8_t* lines;
  size_t lines_length;
  size_t lines_capacity;
  char* end_text;
  bool is_ended;
  uint32_t frames_found;
  qx_cli_preview_frames_function* on_frames;
  void* frames_context;
} qx_cli_preview;

void qx_cli_preview_begin(qx_cli_preview* preview, ftw* engine, bool is_slide,
                          qx_cli_preview_frames_function* on_frames,
                          void* frames_context);

int32_t qx_cli_preview_take(qx_cli_preview* preview,
                            const qx_cli_record* record, ft_err* error);

int32_t qx_cli_preview_feed_waiting_lines(qx_cli_preview* preview,
                                          ft_err* error);

int32_t qx_cli_preview_end(qx_cli_preview* preview, ft_err* error);

void qx_cli_preview_free(qx_cli_preview* preview);

#endif
