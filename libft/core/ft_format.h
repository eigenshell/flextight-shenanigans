/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FORMAT_H
#define FT_FORMAT_H

#include <stdarg.h>
#include <stddef.h>

#ifdef __GNUC__
__attribute__((format(printf, 3, 0)))
#endif
size_t ft_format_list(char* text, size_t capacity, const char* format,
                      va_list values);

#ifdef __GNUC__
__attribute__((format(printf, 3, 4)))
#endif
size_t ft_format(char* text, size_t capacity, const char* format, ...);

#endif
