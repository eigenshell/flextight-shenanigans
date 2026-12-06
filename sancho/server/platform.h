/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_PLATFORM_H
#define FTWEBD_PLATFORM_H

#include <stdint.h>

#include "sc_platform.h"
#include "sc_server.h"

const sc_platform* platform_posix(const char* www_directory_outliving_platform);

int32_t platform_posix_keep_the_tls_record_in(const char* directory);

void platform_posix_count_the_connections_of(
  const sc_server* server_outliving_the_platform);

#endif
