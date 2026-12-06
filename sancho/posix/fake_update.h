/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_FAKE_UPDATE_H
#define FTWEBD_FAKE_UPDATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "http.h"
#include "sc_events.h"
#include "sc_update.h"

#define UPDATE_NO_STEP_DUE UINT32_MAX

int update_init(const char* update_folder_outliving_the_run,
                sc_update_is_busy* is_scanner_busy, void* busy_context,
                sc_events* events_told_of_each_change);

bool update_is_on(void);

void update_current_version(char* out, size_t capacity);

uint32_t update_step_then_ms_until_next(uint32_t now_ms);

void update_route(sc_api_reply* reply, const http_req* r, int segment_count,
                  char** segments, bool is_get, bool is_post);

#endif
