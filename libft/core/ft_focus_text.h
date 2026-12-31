/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FOCUS_TEXT_H
#define FT_FOCUS_TEXT_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focus.h"

int32_t ft_parse_lens(ft_lens* lens, const char* focus_file_text,
                      size_t focus_file_length_bytes, ft_err* error);

#endif
