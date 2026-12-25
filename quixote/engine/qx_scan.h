/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_SCAN_H
#define QX_SCAN_H

#include <stddef.h>

#define QX_SCAN_SCHEMA 10

char* qx_scan_state(const char* scan_json, size_t scan_json_length_bytes);

char* qx_scan_check(const char* record_json, size_t record_json_length_bytes);

#endif
