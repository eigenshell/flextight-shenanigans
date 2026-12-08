/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_JOB_TEXT_H
#define QX_JOB_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool qx_job_text_is_structural(const char* text, size_t length);

char* qx_job_text_changed(const char* was, size_t was_length, const char* now,
                          size_t now_length);

char* qx_job_text_with_probes(const char* text, size_t length,
                              const int32_t* frame_and_probe_pairs,
                              size_t pair_count, int32_t default_probe);

#endif
