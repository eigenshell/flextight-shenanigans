/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_SCAN_RULES_H
#define QX_SCAN_RULES_H

#include <stddef.h>

#include "ft.h"

#define QX_SCAN_RULES_STRIP_PROXY_FILE "strip.dng"
#define QX_SCAN_RULES_STANDARD_PREVIEW_PX 666

char* qx_scan_rules(const char* call_name, const char* facts_json,
                    size_t facts_json_bytes, ft_err* error);

const char* qx_scan_rules_standard_stock(void);

char* qx_scan_rules_part_header(const char* part_head_or_null,
                                size_t part_head_bytes, double preview_px_or_0);

#endif
