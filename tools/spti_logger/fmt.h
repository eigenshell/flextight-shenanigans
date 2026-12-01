/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FT_FMT_H
#define FT_FMT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FT_HEAD_CAPTURE_BYTES 64

int ft_fmt_ioctl_record(char* record_buffer, size_t record_capacity_bytes,
                        unsigned long h_device, unsigned long pid,
                        unsigned long seq, unsigned long tick_count_ms,
                        unsigned long io_code, size_t in_len,
                        const unsigned char* in_head, size_t in_head_len,
                        int success, unsigned long last_error, size_t out_len,
                        const unsigned char* out_head, size_t out_head_len);

#ifdef __cplusplus
}
#endif

#endif
