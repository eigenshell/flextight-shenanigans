/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_PRINT_RULES_H
#define QX_PRINT_RULES_H

#include <stddef.h>

#include "ft.h"

#define QX_PRINT_RULES_NOISE_REDUCTION_ON "{\"nr_sensor\":1,\"nr_chroma\":2}"
#define QX_PRINT_RULES_NOISE_REDUCTION_OFF "{\"nr_sensor\":0,\"nr_chroma\":0}"
#define QX_PRINT_RULES_CLICKS_RESET "[0,0,0,0]"
#define QX_PRINT_RULES_TONE_RESET "[0,0,0,0]"
#define QX_PRINT_RULES_AUTO_NAME_JOIN "_frame"
#define QX_PRINT_RULES_AUTO_NAME_DIGITS 2

char* qx_print_rules(const char* call_name, const char* facts_json,
                     size_t facts_json_bytes, ft_err* error);

#endif
