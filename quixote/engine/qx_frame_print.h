/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FRAME_PRINT_H
#define QX_FRAME_PRINT_H

#include <stdbool.h>
#include <stdint.h>

#include "ft_frame_print.h"
#include "ft_pm.h"
#include "ft_print.h"

typedef struct qx_frame_print {
  ft_emulsion emulsion;
  ft_finish_parameters finish;
  bool prints_with_its_own_finish;
  ft_print_roll balance_roll;
  ft_print_frame balance_frame;
  ft_cmyd clicks;
  ft_tone tone;
  int32_t clockwise_degrees;
  ft_look_detail detail;
} qx_frame_print;

void qx_frame_print_init(qx_frame_print* print, const ft_emulsion* emulsion,
                         const ft_finish_parameters* finish_or_null,
                         ft_cmyd clicks, ft_tone tone,
                         int32_t clockwise_degrees, ft_look_detail detail);

void qx_frame_print_set_balance(qx_frame_print* print,
                                const ft_print_roll* roll,
                                const ft_print_frame* frame);

const ft_emulsion* qx_frame_print_emulsion(qx_frame_print* print);

#endif
