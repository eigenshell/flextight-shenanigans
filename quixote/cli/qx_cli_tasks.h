/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_TASKS_H
#define QX_CLI_TASKS_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_client.h"
#include "qx_cli_frames.h"
#include "qx_cli_scan_file.h"

#define QX_CLI_TASKS_MAX 32
#define QX_CLI_TASKS_NAME_BYTES 96

typedef struct qx_cli_posted_task {
  uint32_t id;
  char name[QX_CLI_TASKS_NAME_BYTES];
  int32_t frames[QX_CLI_FRAMES_MAX];
  uint32_t frame_count;
  char* keys;
  qx_json* record;
  bool is_probe;
  bool is_closed;
} qx_cli_posted_task;

typedef struct qx_cli_posted {
  qx_cli_posted_task tasks[QX_CLI_TASKS_MAX];
  uint32_t count;
  bool is_queue_full;
  bool is_probing;
} qx_cli_posted;

typedef struct qx_cli_tasks_poster {
  qx_cli_client* client;
  const char* token;
  ftw* engine;
  qx_cli_scan_file* scan;
  const qx_cli_frames* frames;
  const char* meta;
  bool is_json;
} qx_cli_tasks_poster;

int32_t qx_cli_tasks_redo(qx_cli_client* client, const char* token, ftw* engine,
                          const char* strip, const char* name, ft_err* error);

int32_t qx_cli_tasks_load_focus_map(const qx_cli_tasks_poster* poster,
                                    ft_err* error);

int32_t qx_cli_tasks_post(const qx_cli_tasks_poster* poster,
                          qx_cli_posted* posted, ft_err* error);

int32_t qx_cli_tasks_find_planned(ftw* engine, const char* strip,
                                  const char* holder, const char* name,
                                  qx_cli_posted_task* found, ft_err* error);

int32_t qx_cli_tasks_record_focus(qx_cli_scan_file* scan, const qx_json* focus,
                                  const qx_json* frames, ft_err* error);

void qx_cli_tasks_free_task(qx_cli_posted_task* task);

void qx_cli_tasks_free(qx_cli_posted* posted);

#endif
