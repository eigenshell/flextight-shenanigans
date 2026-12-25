/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_frame_print.h"

#include <string.h>

void qx_frame_print_init(qx_frame_print* print, const ft_emulsion* emulsion,
                         const ft_finish_parameters* finish_or_null,
                         ft_cmyd clicks, ft_tone tone,
                         int32_t clockwise_degrees, ft_look_detail detail) {
  memset(print, 0, sizeof *print);
  print->emulsion = *emulsion;
  print->prints_with_its_own_finish = finish_or_null != NULL;
  if(finish_or_null) print->finish = *finish_or_null;
  print->clicks = clicks;
  print->tone = tone;
  print->clockwise_degrees = clockwise_degrees;
  print->detail = detail;
}

void qx_frame_print_set_balance(qx_frame_print* print,
                                const ft_print_roll* roll,
                                const ft_print_frame* frame) {
  print->balance_roll = *roll;
  print->balance_frame = *frame;
}

const ft_emulsion* qx_frame_print_emulsion(qx_frame_print* print) {
  if(print->prints_with_its_own_finish)
    print->emulsion.print_parameters = &print->finish;
  return &print->emulsion;
}
