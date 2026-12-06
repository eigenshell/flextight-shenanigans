/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_META_H
#define QX_META_H

#include <stddef.h>
#include <stdint.h>

double qx_meta_number_or_minus1(const char* meta, size_t meta_length,
                                const char* key);

int64_t qx_meta_whole_number_or_minus1(const char* meta, size_t meta_length,
                                       const char* key);

#endif
