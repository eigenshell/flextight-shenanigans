/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_WRITER_H
#define QX_CLI_WRITER_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_connection.h"
#include "qx_cli_library.h"
#include "qx_cli_part.h"
#include "qx_cli_record.h"
#include "qx_cli_scan_file.h"
#include "qx_cli_spool.h"
#include "qx_json.h"

#define QX_CLI_WRITER_FRAMES_MAX 64
#define QX_CLI_WRITER_BASE_BYTES 128
#define QX_CLI_WRITER_WHY_BYTES 256

typedef struct qx_cli_writer_hooks {
  void* context;
  void (*say)(void* context, int32_t number, const char* text, bool is_bad);
  void (*file_written)(void* context, const char* scan_folder,
                       const char* inside_the_scan);
  void (*stop_task)(void* context, uint32_t task_id);
  bool (*is_stop_pressed)(void* context);
  void (*saw_record)(void* context, const qx_cli_record* record);
} qx_cli_writer_hooks;

typedef struct qx_cli_writer_task {
  const char* name;
  uint32_t id;
  uint32_t boot;
  int32_t frames[QX_CLI_WRITER_FRAMES_MAX];
  uint32_t frame_count;
  int32_t written[QX_CLI_WRITER_FRAMES_MAX];
  uint32_t written_count;
  const char* keys;
} qx_cli_writer_task;

typedef struct qx_cli_writer_sink {
  int32_t handle;
  FILE* file;
  bool has_a_file_not_yet_kept;
  uint64_t bytes;
  bool is_done;
  bool is_dead;
  char path[QX_CLI_LIBRARY_PATH_BYTES];
} qx_cli_writer_sink;

typedef struct qx_cli_writer_frame {
  int32_t n;
  int32_t number;
  bool is_numbered_by_this_writer;
  char base[QX_CLI_WRITER_BASE_BYTES];
  qx_cli_writer_sink dng;
  qx_cli_writer_sink jpeg;
  bool has_jpeg;
  bool is_jpeg_left_for_dust_removal;
  qx_json* recipe;
  bool is_done;
  bool is_dead;
  char why[QX_CLI_WRITER_WHY_BYTES];
} qx_cli_writer_frame;

typedef struct qx_cli_writer {
  ftw* engine;
  qx_cli_scan_file* scan;
  qx_cli_writer_task task;
  qx_cli_writer_hooks hooks;
  qx_cli_parts parts;
  bool is_begun;
  bool is_dead;
  bool is_halted;
  bool is_short;
  bool is_finished;
  size_t chunk_bytes;
  int32_t todo[QX_CLI_WRITER_FRAMES_MAX];
  uint32_t todo_count;
  qx_cli_writer_frame frames[QX_CLI_WRITER_FRAMES_MAX];
  uint32_t frame_count;
  char* meta;
} qx_cli_writer;

void qx_cli_writer_begin(qx_cli_writer* writer, ftw* engine,
                         qx_cli_scan_file* scan, const qx_cli_writer_task* task,
                         const qx_cli_writer_hooks* hooks);

void qx_cli_writer_take(qx_cli_writer* writer, const qx_cli_record* record);

void qx_cli_writer_data_lost(qx_cli_writer* writer, const char* said);

uint32_t qx_cli_writer_frames_done(const qx_cli_writer* writer,
                                   int32_t done[QX_CLI_WRITER_FRAMES_MAX]);

void qx_cli_writer_write_spool(qx_cli_writer* writer,
                               qx_cli_spool* live_or_null, const char* path,
                               qx_cli_stop_flag* stop_or_null,
                               const ft_err* lost_or_null);

uint32_t qx_cli_writer_frames_left_for_dust_removal(
  const qx_cli_writer* writer, int32_t left[QX_CLI_WRITER_FRAMES_MAX]);

bool qx_cli_writer_is_whole(const qx_cli_writer* writer);

void qx_cli_writer_free(qx_cli_writer* writer);

#endif
