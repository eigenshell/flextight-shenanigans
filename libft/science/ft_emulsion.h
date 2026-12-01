/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_EMULSION_H
#define FT_EMULSION_H

#include <stdint.h>

#include "ft_print.h"

/* bump when an emulsion, a module or a .cube changes */
#define FT_EMULSION_REV 2

const ft_emulsion* ft_find_emulsion(const char* id);

const ft_emulsion* ft_get_emulsion_at(uint32_t index);

#endif
