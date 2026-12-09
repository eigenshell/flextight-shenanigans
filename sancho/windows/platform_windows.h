/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PLATFORM_WINDOWS_H
#define PLATFORM_WINDOWS_H

#include <stdint.h>

#include "sc_platform.h"
#include "sc_server.h"

const sc_platform* platform_windows(
  const char* www_directory_outliving_platform);

uint32_t platform_windows_now_ms(void);

int32_t platform_windows_keep_the_tls_record_in(const char* directory);

void platform_windows_count_the_connections_of(
  const sc_server* server_outliving_the_platform);

#endif
