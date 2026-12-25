/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_PRINT_H
#define QX_CLI_PRINT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "qx_cli_command.h"
#include "qx_cli_recipe.h"

#define QX_CLI_PRINT_OWN_PAPER_WORD "own"

typedef struct qx_cli_print_settings {
  const char* emulsion_or_null;
  const char* paper_or_null;
  bool has_clicks;
  int32_t cmyd_clicks[QX_CLI_RECIPE_NUMBERS_PER_LIST];
  bool has_tone;
  int32_t tone[QX_CLI_RECIPE_NUMBERS_PER_LIST];
  bool has_rotate;
  int32_t clockwise_degrees;
  const char* name_or_null;
} qx_cli_print_settings;

typedef struct qx_cli_print_options {
  const char* library_folder;
  const char* scan_name;
  int32_t frame_or_0_for_every_scanned_frame;
  qx_cli_print_settings settings;
  bool is_json;
} qx_cli_print_options;

int32_t qx_cli_print_read_clicks(
  const char* text, int32_t cmyd_clicks[QX_CLI_RECIPE_NUMBERS_PER_LIST],
  ft_err* error);

int32_t qx_cli_print_read_tone(const char* text,
                               int32_t tone[QX_CLI_RECIPE_NUMBERS_PER_LIST],
                               ft_err* error);

int32_t qx_cli_print_read_whole_number(const char* text, const char* what,
                                       int32_t* number, ft_err* error);

const char* qx_cli_print_paper_id(const char* paper_word);

bool qx_cli_print_has_frame_settings(const qx_cli_print_settings* settings);

qx_cli_exit qx_cli_print(const qx_cli_print_options* options);

#endif
