/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SCRIPTED_WIFI_H
#define SCRIPTED_WIFI_H

#include <stdint.h>

#include "sc_app.h"
#include "sc_platform.h"

#define SCRIPTED_WIFI_FLASH_BYTES (256 * 1024)
#define SCRIPTED_WIFI_FLASH_SECTOR_BYTES 4096
#define SCRIPTED_WIFI_FLASH_PAGE_BYTES 256

int32_t scripted_wifi_start(const sc_platform* platform_outliving_the_wifi,
                            const sc_flash* saved_networks_outliving_the_wifi);

#endif
