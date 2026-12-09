/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_SCAN_RULES_H
#define QX_SCAN_RULES_H

#include <stddef.h>

#include "ft.h"

#define QX_SCAN_RULES_STRIP_PROXY_FILE "strip.dng"
#define QX_SCAN_RULES_STANDARD_PREVIEW_PX 666

char* qx_scan_rules(const char* call_name, const char* facts_json,
                    size_t facts_json_bytes, ft_err* error);

#endif
