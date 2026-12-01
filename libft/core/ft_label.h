/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_LABEL_H
#define FT_LABEL_H

#include <stddef.h>
#include <stdint.h>

uint32_t ft_hash_label(const char* label_utf8, size_t label_bytes);

#endif
