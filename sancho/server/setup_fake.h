/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_SETUP_FAKE_H
#define FTWEBD_SETUP_FAKE_H

#include <stdbool.h>
#include <stdint.h>

#include "http.h"

int32_t setup_fake_init(const char* flash_path_or_null_for_a_temporary_file);

void setup_fake_answer_as_ap_on_port(uint16_t listening_port);

bool setup_fake_route(http_req* r, sc_api_reply* reply);

#endif
