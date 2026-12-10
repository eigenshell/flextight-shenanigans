/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_FRAMES_H
#define QX_CLI_FRAMES_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ft_text.h"
#include "ftweb.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_writer.h"

#define QX_CLI_FRAMES_MAX QX_CLI_WRITER_FRAMES_MAX

typedef struct qx_cli_frames_choice {
  const char* frames_or_null_for_all;
  const char* job_file_or_null;
  bool is_fastest;
  bool is_probe_on;
  bool is_dust_removed;
  double scan_ppi;
} qx_cli_frames_choice;

typedef struct qx_cli_frames {
  int32_t numbers[QX_CLI_FRAMES_MAX];
  uint32_t count;
  int32_t chosen[QX_CLI_FRAMES_MAX];
  uint32_t chosen_count;
  bool is_fastest;
  bool is_probe_on;
  bool is_dust_removed;
  double scan_ppi;
  double scan_px;
} qx_cli_frames;

typedef struct qx_cli_frames_plan {
  const qx_cli_frames* frames;
  const int32_t* planned;
  uint32_t planned_count;
  bool is_empty_without_sizes;
  bool has_decision;
} qx_cli_frames_plan;

int32_t qx_cli_frames_parse_choice(const char* text, bool* is_all,
                                   int32_t picked[QX_CLI_FRAMES_MAX],
                                   uint32_t* picked_count, ft_err* error);

int32_t qx_cli_frames_set_up(ftw* engine, qx_cli_scan_file* scan,
                             const char* meta,
                             const qx_cli_frames_choice* choice,
                             qx_cli_frames* frames, ft_err* error);

void qx_cli_frames_write_plan_spec(const qx_cli_frames_plan* plan,
                                   ft_text_buffer* out);

void qx_cli_frames_write_print(const qx_json* print_state, ft_text_buffer* out);

void qx_cli_frames_write_decisions(const qx_cli_frames* frames,
                                   ft_text_buffer* out);

#endif
