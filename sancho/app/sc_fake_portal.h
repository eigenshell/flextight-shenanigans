/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FAKE_PORTAL_H
#define SC_FAKE_PORTAL_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_flash.h"
#include "sc_platform.h"
#include "sc_setup.h"

#define SC_FAKE_PORTAL_FLASH_BYTES (256 * 1024)
#define SC_FAKE_PORTAL_FLASH_SECTOR_BYTES 4096
#define SC_FAKE_PORTAL_FLASH_PAGE_BYTES 256
#define SC_FAKE_PORTAL_CONNECTION_OUT_BYTES_MIN \
  (SC_API_HEAD_AND_CHUNK_FRAME_MAX + SC_SETUP_REPLY_MAX)

typedef struct sc_fake_portal_config {
  const sc_platform* platform;
  const sc_flash* flash;
} sc_fake_portal_config;

int32_t sc_fake_portal_start(
  const sc_fake_portal_config* config_outliving_the_portal);

bool sc_fake_portal_route(const sc_conn_request* request, sc_api_reply* reply);

sc_api_route_result sc_fake_portal_extra_route(void* unused_context,
                                               const sc_conn_request* request,
                                               sc_api_reply* reply);

#endif
