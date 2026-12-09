/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_LIBRARY_H
#define QX_LIBRARY_H

#include <stddef.h>

#define QX_LIBRARY_FORMAT "flextight-library"
#define QX_LIBRARY_SCHEMA 1

char* qx_library_state(const char* library_json, size_t length);

char* qx_library_new_text(void);

#endif
