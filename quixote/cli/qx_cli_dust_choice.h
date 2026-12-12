/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_DUST_CHOICE_H
#define QX_CLI_DUST_CHOICE_H

#include <stdint.h>

#include "qx_json.h"

#define QX_CLI_DUST_CHOICE_FRAMES_MAX 64

typedef struct qx_cli_dust_choice {
  int32_t kept_on[QX_CLI_DUST_CHOICE_FRAMES_MAX];
  uint32_t kept_on_count;
  int32_t rendered[QX_CLI_DUST_CHOICE_FRAMES_MAX];
  uint32_t rendered_count;
} qx_cli_dust_choice;

void qx_cli_dust_choose_one_frame(const qx_json* entry, int32_t frame,
                                  qx_cli_dust_choice* chosen);

void qx_cli_dust_choose_every_scanned_frame(const qx_json* scan,
                                            qx_cli_dust_choice* chosen);

#endif
