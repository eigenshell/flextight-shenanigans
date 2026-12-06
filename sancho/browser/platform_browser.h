/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PLATFORM_BROWSER_H
#define PLATFORM_BROWSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_platform.h"
#include "sc_server.h"

const sc_platform* platform_browser(void);

int32_t platform_browser_read_random(uint8_t* bytes, size_t length_bytes);

void platform_browser_forget_the_wakes(void);

bool platform_browser_was_woken(void);

void platform_browser_count_the_connections_of(
  const sc_server* server_outliving_the_platform);

#endif
