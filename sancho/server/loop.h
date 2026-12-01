/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_LOOP_H
#define FTWEBD_LOOP_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_api.h"
#include "sc_conn.h"

#define LOOP_KEPT_CONNECTION_IDLE_MS 30000
#define LOOP_CONNECTIONS_MAX 64
#define LOOP_NO_TICK_DUE UINT32_MAX

typedef sc_api_route_result loop_route_function(const sc_conn_request* request,
                                                sc_api_reply* reply);

typedef struct loop_config {
  int listening_nonblocking_fd;
  bool is_tls;
  sc_api* api;
  loop_route_function* route;
  uint32_t (*tick_then_ms_until_next)(void);
} loop_config;

int loop_init(void);

void loop_wake(void);

void loop_wake_hook(void* unused_context);

void loop_run(const loop_config* config);

#endif
