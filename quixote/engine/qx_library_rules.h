/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_LIBRARY_RULES_H
#define QX_LIBRARY_RULES_H

#include <stddef.h>

#include "ft.h"

#define QX_LIBRARY_RULES_STAGED_WRITE_SUFFIX ".crswap"
#define QX_LIBRARY_RULES_NO_SCAN_JSON "no scan.json"
#define QX_LIBRARY_RULES_RENDER_BAND_ROWS 64
#define QX_LIBRARY_RULES_LOOK_BAND_ROWS 256
#define QX_LIBRARY_RULES_LOOK_LONG_SIDE_PX 2048

char* qx_library_rules(const char* call_name, const char* facts_json,
                       size_t facts_json_bytes, ft_err* error);

#endif
