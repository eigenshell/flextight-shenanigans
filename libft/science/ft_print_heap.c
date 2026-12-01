/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>

#include "ft_print_private.h"
#include "ft_render_private.h"

ft_render* ft_new_render(void) { return calloc(1, sizeof(ft_render)); }

void ft_free_render(ft_render* render) { free(render); }

ft_print_render* ft_new_print_render(void) {
  return calloc(1, sizeof(ft_print_render));
}

void ft_free_print_render(ft_print_render* render) { free(render); }
