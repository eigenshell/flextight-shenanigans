/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_CONTROL_H
#define FTWEBD_CONTROL_H

/* Locks, always taken in this order, never the other way: control's
 * (here) -> the queue's (sc_queue_has_job, sc_queue_end_job) -> the
 * ledger's -> the focus map's -> the events' (sc_events.h) -> the file
 * lock (task_write_file). Nothing that runs under the queue's lock calls
 * in here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api.h"

#define CONTROL_WATCHDOG_MAX_PERIOD_MS 1000

typedef enum {
  CONTROL_OK,
  CONTROL_NO_TOKEN,
  CONTROL_WRONG_TOKEN
} control_check;

uint32_t control_now_ms(void);

uint32_t control_clock(void* unused_context);

void control_init(sc_api* api_outliving_control);

uint32_t control_alive_ms(void);

sc_api_route_result control_route(const sc_api_request* request,
                                  sc_api_reply* reply);

void control_enter(void);
void control_leave(void);

control_check control_touch(const char* token_or_empty);

void control_tick(void);

#endif
