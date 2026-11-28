/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L /* clock_gettime */
#endif
#include "control.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "sc_api.h"
#include "sc_thread.h"

/* the watchdog's checks per alive_ms, at least */
#define WATCHDOG_CHECKS_PER_ALIVE 10
/* ms per second, ns per ms */
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000

static struct {
  /* guards the API: one caller at a time (the loop, and the threads
   * that still call in: the microcode's, the fake's update) */
  sc_lock lock;
  sc_api* api;
} C;

uint32_t control_now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  /* safe: the ms wrap at 2^32 by design (differences stay right) */
  return (uint32_t)((uint64_t)now.tv_sec * MS_PER_SECOND +
                    (uint64_t)now.tv_nsec / NS_PER_MS);
}

uint32_t control_clock(void* context) {
  (void)context;
  return control_now_ms();
}

void control_init(sc_api* api) {
  sc_lock_init(&C.lock);
  C.api = api;
}

uint32_t control_alive_ms(void) { return sc_api_alive_ms(C.api); }

sc_api_route_result control_route(const sc_api_request* request,
                                  sc_api_reply* reply) {
  sc_lock_take(&C.lock);
  sc_api_route_result result = sc_api_route(C.api, request, reply);
  sc_lock_give(&C.lock);
  return result;
}

bool control_open_events(const sc_api_request* request, uint32_t waited_ms,
                         sc_api_reply* reply) {
  sc_lock_take(&C.lock);
  bool is_filled = sc_api_open_events(C.api, request, waited_ms, reply);
  sc_lock_give(&C.lock);
  return is_filled;
}

int32_t control_pull(sc_api_reply* reply, char* out, size_t capacity) {
  sc_lock_take(&C.lock);
  int32_t n = sc_api_reply_pull(reply, out, capacity);
  sc_lock_give(&C.lock);
  return n;
}

void control_end_reply(sc_api_reply* reply) {
  sc_lock_take(&C.lock);
  sc_api_reply_end(reply);
  sc_lock_give(&C.lock);
}

sc_api_socket* control_socket_open(void) {
  sc_lock_take(&C.lock);
  sc_api_socket* socket = sc_api_socket_open(C.api);
  sc_lock_give(&C.lock);
  return socket;
}

void control_socket_received(sc_api_socket* socket, const uint8_t* bytes,
                             size_t n) {
  sc_lock_take(&C.lock);
  sc_api_socket_received(socket, bytes, n);
  sc_lock_give(&C.lock);
}

int32_t control_socket_pull(sc_api_socket* socket, uint8_t* out,
                            size_t capacity) {
  sc_lock_take(&C.lock);
  int32_t n = sc_api_socket_pull(socket, out, capacity);
  sc_lock_give(&C.lock);
  return n;
}

void control_socket_end(sc_api_socket* socket) {
  sc_lock_take(&C.lock);
  sc_api_socket_end(socket);
  sc_lock_give(&C.lock);
}

control_check control_touch(const char* token) {
  sc_lock_take(&C.lock);
  sc_api_check check = sc_api_touch(C.api, token);
  sc_lock_give(&C.lock);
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
  uint32_t period_ms = sc_api_alive_ms(C.api) / WATCHDOG_CHECKS_PER_ALIVE;
  if(period_ms > CONTROL_WATCHDOG_MS) period_ms = CONTROL_WATCHDOG_MS;
  if(has_ticked && now - last_ms < period_ms) return;
  has_ticked = true;
  last_ms = now;
  sc_lock_take(&C.lock);
  sc_api_tick(C.api);
  sc_lock_give(&C.lock);
}
