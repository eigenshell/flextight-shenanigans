/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_LOG_INDEX_H
#define QX_LOG_INDEX_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "qx_log_json.h"
#include "qx_out.h"

typedef enum qx_log_end {
  QX_LOG_END_WHOLE,
  QX_LOG_END_CUT_OFF,
  QX_LOG_END_MALFORMED
} qx_log_end;

const char* qx_log_end_name(qx_log_end end);

typedef struct qx_log_summary {
  size_t whole_bytes;
  uint64_t last_block;
  uint64_t lines;
  qx_log_end end;
} qx_log_summary;

typedef struct qx_log_map_entry {
  int32_t kind;
  uint64_t frame;
  qx_log_text text;
  qx_log_id id;
  uint64_t hash;
} qx_log_map_entry;

typedef struct qx_log_map {
  qx_log_map_entry* entries;
  size_t count;
  size_t capacity;
  size_t* slots;
  size_t slot_count;
} qx_log_map;

int32_t qx_log_map_remember_topic(qx_log_map* map, qx_log_text topic,
                                  qx_log_id id, ft_err* error);

int32_t qx_log_map_remember_frame(qx_log_map* map, uint64_t frame,
                                  qx_log_text topic, qx_log_id id,
                                  ft_err* error);

int32_t qx_log_map_write_index(const qx_log_map* map,
                               const qx_log_summary* summary,
                               size_t limit_bytes, qx_out* json, ft_err* error);

void qx_log_map_free(qx_log_map* map);

#endif
