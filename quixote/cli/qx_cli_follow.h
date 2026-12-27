/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_FOLLOW_H
#define QX_CLI_FOLLOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ftweb.h"
#include "qx_cli_client.h"
#include "qx_cli_part.h"
#include "qx_cli_record.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_tasks.h"
#include "qx_json.h"

typedef struct qx_cli_follow_facts {
  ftw* engine;
  qx_cli_client* client;
  const char* token;
  qx_cli_scan_file* scan;
  const char* holder_type;
  const char* preview_meta;
  const qx_cli_posted_task* task;
} qx_cli_follow_facts;

typedef struct qx_cli_follow {
  qx_cli_follow_facts facts;
  qx_cli_parts parts;
  bool is_broken;
  bool is_first_image_taken;
  qx_json* edge;
  bool is_edge_begun;
  bool is_edge_bad;
  bool has_band_check;
  qx_json* band;
  uint8_t* band_lines;
  size_t band_lines_length;
  size_t band_lines_capacity;
  uint32_t lines_seen;
  bool has_window_part;
} qx_cli_follow;

void qx_cli_follow_begin(qx_cli_follow* follow,
                         const qx_cli_follow_facts* facts);

void qx_cli_follow_take(qx_cli_follow* follow, const qx_cli_record* record);

void qx_cli_follow_free(qx_cli_follow* follow);

#endif
