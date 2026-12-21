/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HOLDERS_DIR_H
#define HOLDERS_DIR_H

#include <stdint.h>

#include "sc_app.h"

typedef struct holders_dir_files {
  ft_holder_file files[FT_HOLDER_COUNT_MAX];
  uint32_t count;
} holders_dir_files;

#define HOLDERS_DIR_ERROR_BYTES 1200

holders_dir_files* holders_dir_read(const char* folder,
                                    char error[HOLDERS_DIR_ERROR_BYTES]);

#endif
