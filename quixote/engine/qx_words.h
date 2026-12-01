/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_WORDS_H
#define QX_WORDS_H

#include <stddef.h>
#include <stdint.h>

#include "ft_microcode.h"

char* qx_words_update_view(const char* sancho_update_status_json,
                           size_t status_length_bytes,
                           const char* running_version_if_other_or_empty);

char* qx_words_microcode_status(const char* sancho_microcode_status_json,
                                size_t status_length_bytes);

char* qx_words_microcode_sent(int32_t http_status, const char* answer_json,
                              size_t answer_length_bytes);

char* qx_words_microcode_picked(const ft_microcode_match* match,
                                size_t file_length_bytes,
                                const char* file_name);

#endif
