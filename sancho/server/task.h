/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_TASK_H
#define FTWEBD_TASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

int task_write_file(const char* path, const char* bytes, size_t length_bytes);

int task_sync_file(const char* path, const char* bytes, size_t length_bytes);

/* localtime(when) copied into out under one lock: ftwebd's HTTP
 * threads and the executor share localtime's struct (C99 has no
 * localtime_r). 0, or -1 (out zeroed). */
int task_local_time(time_t when, struct tm* out);

#endif
