/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_MOTOR_POSITIONS_H
#define FT_MOTOR_POSITIONS_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_motor_positions_page.h"

#define FT_FOCUS_TXT_OF_SCANNERS_POSITIONS_START "# motor positions in scanner "

int32_t ft_make_focus_txt_of_motor_positions_page(
  const ft_motor_positions_page* page, char* focus_txt, size_t capacity,
  size_t* length_bytes, ft_err* error);

#endif
