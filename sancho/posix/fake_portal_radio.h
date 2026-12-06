/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FAKE_PORTAL_RADIO_H
#define FTWEBD_FAKE_PORTAL_RADIO_H

#include <stdbool.h>
#include <stdint.h>

#include "http.h"

int32_t fake_portal_radio_init(
  const char* flash_path_or_null_for_a_temporary_file);

bool fake_portal_radio_route(http_req* r, sc_api_reply* reply);

#endif
