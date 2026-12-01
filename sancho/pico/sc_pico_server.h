/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_SERVER_H
#define SC_PICO_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_conn.h"

#define SC_PICO_SERVER_CONNECTIONS 4
#define SC_PICO_SERVER_WAITING 8
#define BROWSER_CONNECTIONS_PER_HOST 6
_Static_assert(SC_PICO_SERVER_CONNECTIONS + SC_PICO_SERVER_WAITING >=
                 BROWSER_CONNECTIONS_PER_HOST,
               "a browser's whole pool is served or waits, never refused");
#define SC_PICO_SERVER_PORT 443
#define SC_PICO_SERVER_HANDSHAKE_TIMEOUT_MS 10000

int32_t sc_pico_server_start(const sc_conn_config* config);

bool sc_pico_server_poll_is_busy(uint32_t now_ms);

void sc_pico_server_drop_handshakes(void);

uint32_t sc_pico_server_connections_in_use(void);
uint32_t sc_pico_server_connections_waiting(void);

#endif
