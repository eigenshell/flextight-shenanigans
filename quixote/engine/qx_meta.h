/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_META_H
#define QX_META_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

double qx_meta_number_or_minus1(const char* meta, size_t meta_length,
                                const char* key);

int64_t qx_meta_whole_number_or_minus1(const char* meta, size_t meta_length,
                                       const char* key);

bool qx_meta_text(const char* meta, size_t meta_length, const char* key,
                  char* text, size_t capacity);

#endif
