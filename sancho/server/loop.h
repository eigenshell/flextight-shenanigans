/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_LOOP_H
#define FTWEBD_LOOP_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_conn.h"

#define LOOP_CONNECTIONS_MAX 64
#define LOOP_NO_TICK_DUE UINT32_MAX

typedef struct loop_config {
  int listening_nonblocking_fd;
  bool is_tls;
  const sc_conn_config* connection;
  uint32_t (*tick_then_ms_until_next)(void);
} loop_config;

int loop_init(void);

void loop_wake(void);

void loop_wake_hook(void* unused_context);

void loop_run(const loop_config* config);

void loop_drop_handshakes(void);

uint32_t loop_connections_in_use(void);

#endif
