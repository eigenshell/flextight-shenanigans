/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "emulated_host.h"

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io_host.h"

#define THE_ONLY_CANDIDATE_INDEX 0

static const char* g_only_device_path_or_null;

const char* emulated_socket_path_or_null(void) {
  if(g_only_device_path_or_null != NULL) return g_only_device_path_or_null;
  return getenv(EMULATOR_SOCKET_VARIABLE);
}

static void survive_a_closed_stdout_to_send_the_end_descriptor(void) {
  signal(SIGPIPE, SIG_IGN);
}

void io_host_init(void) {
  survive_a_closed_stdout_to_send_the_end_descriptor();
}

void io_set_device_path(const char* only_device_path_or_null) {
  g_only_device_path_or_null = only_device_path_or_null;
}

bool io_candidate_path(int32_t candidate_index, char* path,
                       size_t path_capacity_bytes) {
  const char* socket_path = emulated_socket_path_or_null();
  if(candidate_index != THE_ONLY_CANDIDATE_INDEX ||
     socket_path == NULL ||
     strlen(socket_path) >= path_capacity_bytes)
    return false;
  strcpy(path, socket_path);
  return true;
}

int32_t io_catch_ctrl_c(io_stop_function* stop) {
  (void)stop;
  return 0;
}

void io_own_exe_path(char exe_path_or_empty[IO_PATH_MAX + 1]) {
  ssize_t length = readlink("/proc/self/exe", exe_path_or_empty, IO_PATH_MAX);
  exe_path_or_empty[length > 0 && length < IO_PATH_MAX ? length : 0] = 0;
}
