/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_UPDATE_H
#define FTWEBD_UPDATE_H

#include <stdbool.h>
#include <stddef.h>

#include "http.h"
#include "sc_events.h"
#include "sc_queue.h"
#include "sc_update.h"

int update_init(const char* update_folder_outliving_the_run,
                sc_queue* idle_gate_queue,
                sc_events* events_told_of_each_change);

bool update_is_on(void);

void update_current_version(char* out, size_t capacity);

void update_route(sc_api_reply* reply, const http_req* r, int segment_count,
                  char** segments, bool is_get, bool is_post);

#endif
