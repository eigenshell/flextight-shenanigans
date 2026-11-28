/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The page's files written whole (task_write_file), and the event
 * stream's events (GET /api/tasks/events): one numbering (rev) for
 * every event ftwebd sends. A line of a task (its progress, its
 * scanner's messages) is kept in a ring of TASK_RING; of the queue's
 * snapshot and the session only the latest is kept (a newer one says
 * everything an older one did). Thread-safe: one lock (the ring's). */
#ifndef FTWEBD_TASK_H
#define FTWEBD_TASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* b[0..n) as path: written to path.tmp and renamed over it, so a reader
 * has the old file or the new one, whole, and a failed write leaves path
 * as it was. 0 or -1 */
int task_write_file(const char* path, const char* b, size_t n);

/* task_write_file with the bytes flushed to the disk (fsync) before
 * the rename: a power loss leaves the old file or the new one. 0 or
 * -1 */
int task_sync_file(const char* path, const char* b, size_t n);

/* localtime(when) copied into out under one lock: ftwebd's HTTP
 * threads and the executor share localtime's struct (C99 has no
 * localtime_r). 0, or -1 (out zeroed). */
int task_local_time(time_t when, struct tm* out);

#endif
