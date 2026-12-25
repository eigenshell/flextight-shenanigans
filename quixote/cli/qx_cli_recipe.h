/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_RECIPE_H
#define QX_CLI_RECIPE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_cli_library.h"
#include "qx_json.h"

typedef struct qx_cli_recipe_frame {
  ftw* engine;
  const char* library_folder;
  const qx_cli_place* place;
  int32_t frame;
  qx_json* read;
  const qx_json* scan;
  const qx_json* entry;
  qx_json* check;
  FILE* raw;
  uint64_t raw_bytes;
} qx_cli_recipe_frame;

#define QX_CLI_RECIPE_NUMBERS_PER_LIST 4

typedef struct qx_cli_recipe {
  const char* emulsion_or_null;
  const char* paper_or_null;
  int32_t cmyd_clicks[QX_CLI_RECIPE_NUMBERS_PER_LIST];
  int32_t tone[QX_CLI_RECIPE_NUMBERS_PER_LIST];
  int32_t clockwise_degrees;
  const qx_json* detail_or_null;
  const qx_json* job_or_null;
} qx_cli_recipe;

int32_t qx_cli_recipe_open(qx_cli_recipe_frame* opened, ftw* engine,
                           const char* library_folder,
                           const qx_cli_place* place, int32_t frame,
                           const qx_json* out_folder_names_or_null,
                           ft_err* error);

const char* qx_cli_recipe_checked(const qx_cli_recipe_frame* opened,
                                  const char* key);

void qx_cli_recipe_of_the_frame(const qx_json* scan, const qx_json* entry,
                                qx_cli_recipe* recipe);

int32_t qx_cli_recipe_set(ftw* target, int32_t frame,
                          const qx_cli_recipe* recipe, ft_err* error);

uint8_t* qx_cli_recipe_read_head(const qx_cli_recipe_frame* opened,
                                 size_t* head_bytes, ft_err* error);

int32_t qx_cli_recipe_read_rows(const qx_cli_recipe_frame* opened,
                                uint64_t at_bytes, uint8_t* rows,
                                size_t row_bytes, ft_err* error);

qx_json* qx_cli_recipe_fields(ftw* target, ft_err* error);

double qx_cli_recipe_number_or_nan(const qx_json* object, const char* key);

void qx_cli_recipe_close(qx_cli_recipe_frame* opened);

#endif
