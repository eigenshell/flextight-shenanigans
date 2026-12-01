/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>

#include "ft_output_private.h"

ft_output* ft_new_output(void) { return calloc(1, sizeof(ft_output)); }

void ft_free_output(ft_output* output) { free(output); }
