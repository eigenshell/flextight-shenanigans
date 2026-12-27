/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_white.h"

#include <stdio.h>
#include <string.h>

void qx_cli_white_say_if_clipped(const char* task_name, ftw* engine,
                                 const qx_cli_parts* parts,
                                 const qx_cli_part* part) {
  const qx_cli_part* calibrated = qx_cli_parts_calibration_of(parts, part);
  const char* head = part->header != NULL ? part->header : "";
  if(ftw_white_check(engine, calibrated->cal, calibrated->cal_length, head,
                     strlen(head)) != 0) {
    fprintf(stderr, "qx: %s: %s (white not checked)\n", task_name,
            ftw_error(engine));
    return;
  }
  if(ftw_out_len(engine) == 0) return;
  fprintf(stderr, "qx: %s: %.*s\n", task_name, (int)ftw_out_len(engine),
          (const char*)ftw_out(engine));
}
