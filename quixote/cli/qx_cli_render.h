/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_RENDER_H
#define QX_CLI_RENDER_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_command.h"
#include "qx_cli_library.h"

#define QX_CLI_RENDER_FRAMES_MAX 64

typedef struct qx_cli_render_options {
  const char* library_folder;
  const char* scan_name;
  int32_t frame_or_0_for_the_unrendered;
  bool is_json;
} qx_cli_render_options;

int32_t qx_cli_render_frame(ftw* engine, const char* library_folder,
                            const qx_cli_place* place, int32_t frame,
                            bool is_json);

qx_cli_exit qx_cli_render_frames(ftw* engine, const char* library_folder,
                                 const qx_cli_place* place,
                                 const int32_t* frames, uint32_t frame_count,
                                 bool is_json);

qx_cli_exit qx_cli_render(const qx_cli_render_options* options);

#endif
