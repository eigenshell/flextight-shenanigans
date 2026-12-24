/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_PREVIEW_H
#define QX_CLI_PREVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_holder.h"
#include "ftweb.h"
#include "qx_cli_part.h"
#include "qx_cli_record.h"
#include "qx_cli_replay.h"

typedef void qx_cli_preview_frames_function(void* context,
                                            const char* sealed_json,
                                            size_t length);

typedef void qx_cli_preview_part_function(void* context,
                                          const qx_cli_parts* parts,
                                          const qx_cli_part* part);

typedef struct qx_cli_preview {
  ftw* engine;
  bool is_slide;
  int32_t first_frame;
  qx_cli_parts parts;
  bool is_stream_begun;
  char* header;
  char holder[FT_HOLDER_ID_MAX];
  uint32_t frames_found;
  qx_cli_preview_frames_function* on_frames;
  void* frames_context;
  qx_cli_preview_part_function* on_first_image;
  void* first_image_context;
  uint32_t test_stall_before_the_image_ms;
} qx_cli_preview;

void qx_cli_preview_begin(qx_cli_preview* preview, ftw* engine, bool is_slide,
                          int32_t first_frame,
                          qx_cli_preview_frames_function* on_frames,
                          void* frames_context);

void qx_cli_preview_set_holder(qx_cli_preview* preview, const char* holder);

void qx_cli_preview_on_first_image(qx_cli_preview* preview,
                                   qx_cli_preview_part_function* on_part,
                                   void* context);

int32_t qx_cli_preview_take(qx_cli_preview* preview,
                            const qx_cli_record* record, ft_err* error);

int32_t qx_cli_preview_feed_waiting_lines(qx_cli_preview* preview,
                                          ft_err* error);

bool qx_cli_preview_is_ended(const qx_cli_preview* preview);

const char* qx_cli_preview_end_text(const qx_cli_preview* preview);

int32_t qx_cli_preview_end(qx_cli_preview* preview, ft_err* error);

char* qx_cli_preview_header_or_standard(ftw* engine, const char* part_header,
                                        ft_err* error);

qx_cli_replay_outcome qx_cli_preview_replay(qx_cli_preview* preview,
                                            qx_cli_spool* live_or_null,
                                            const char* path,
                                            qx_cli_stop_flag* stop_or_null,
                                            ft_err* error);

void qx_cli_preview_free(qx_cli_preview* preview);

#endif
