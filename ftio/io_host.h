/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IO_HOST_H
#define IO_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IO_PATH_MAX 4096
#define IO_SCANNER_DEVICE_NAME "/dev/sgN"

void io_host_init(void);

void io_set_device_path(const char* only_device_path_or_null);

bool io_candidate_path(int32_t candidate_index, char* path,
                       size_t path_capacity_bytes);

typedef void io_stop_function(void);

int32_t io_catch_ctrl_c(io_stop_function* stop);

void io_own_exe_path(char exe_path_or_empty[IO_PATH_MAX + 1]);

#endif
