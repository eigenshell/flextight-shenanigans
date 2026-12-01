/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "control.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "sc_api.h"
#include "sc_thread.h"

#define WATCHDOG_MIN_CHECKS_PER_ALIVE_PERIOD 10
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000

static struct {
  sc_lock api_lock;
  sc_api* api;
} C;

uint32_t control_now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  uint64_t monotonic_ms =
    (uint64_t)now.tv_sec * MS_PER_SECOND + (uint64_t)now.tv_nsec / NS_PER_MS;
  uint32_t ms_wrapping_at_2_to_the_32 = (uint32_t)monotonic_ms;
  return ms_wrapping_at_2_to_the_32;
}

uint32_t control_clock(void* unused_context) {
  (void)unused_context;
  return control_now_ms();
}

void control_init(sc_api* api_outliving_control) {
  sc_lock_init(&C.api_lock);
  C.api = api_outliving_control;
}

uint32_t control_alive_ms(void) { return sc_api_alive_ms(C.api); }

sc_api_route_result control_route(const sc_api_request* request,
                                  sc_api_reply* reply) {
  sc_lock_take(&C.api_lock);
  sc_api_route_result result = sc_api_route(C.api, request, reply);
  sc_lock_give(&C.api_lock);
  return result;
}

void control_enter(void) { sc_lock_take(&C.api_lock); }

void control_leave(void) { sc_lock_give(&C.api_lock); }

control_check control_touch(const char* token_or_empty) {
  sc_lock_take(&C.api_lock);
  sc_api_check check = sc_api_touch(C.api, token_or_empty);
  sc_lock_give(&C.api_lock);
  switch(check) {
    case SC_API_CONTROLLER:
      return CONTROL_OK;
    case SC_API_NO_TOKEN:
      return CONTROL_NO_TOKEN;
    case SC_API_WRONG_TOKEN:
      return CONTROL_WRONG_TOKEN;
  }
  return CONTROL_WRONG_TOKEN;
}

void control_tick(void) {
  static uint32_t last_ms;
  static bool has_ticked;
  uint32_t now = control_now_ms();
  uint32_t period_ms =
    sc_api_alive_ms(C.api) / WATCHDOG_MIN_CHECKS_PER_ALIVE_PERIOD;
  if(period_ms > CONTROL_WATCHDOG_MAX_PERIOD_MS) {
    period_ms = CONTROL_WATCHDOG_MAX_PERIOD_MS;
  }
  if(has_ticked && now - last_ms < period_ms) return;
  has_ticked = true;
  last_ms = now;
  sc_lock_take(&C.api_lock);
  sc_api_run_watchdog(C.api);
  sc_lock_give(&C.api_lock);
}
