/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_output.h"
#include "ft_print.h"
#include "ft_render.h"

int declare_one_on_the_stack(void) {
  COMPILED_TYPE compiled;
  return (int)sizeof compiled;
}
