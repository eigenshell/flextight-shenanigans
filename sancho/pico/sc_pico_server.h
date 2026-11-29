/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's HTTPS server on the Pico (the Pico port, Part D): port 443 of
 * every interface, lwIP's raw TCP under mbedTLS (sc_pico_tls.h), each
 * connection's HTTP the portable sc_conn (sc_conn.h: the same state
 * machine as ftwebd's loop). SC_PICO_SERVER_CONNECTIONS connections at
 * once, each with its TLS session (~22 KB of heap: a 16 KiB record in,
 * 4 KiB out); a browser's further connections wait accepted, unread,
 * until one ends (an idle kept-alive one is closed for them), so its
 * six-at-once pool never gets a refusal. Port 80 is sc_pico_http's (the
 * setup portal on the AP; on the station, a redirect here). Everything
 * runs on core 0's loop: lwIP's callbacks only queue, sc_pico_server_poll
 * does the work. */
#ifndef SC_PICO_SERVER_H
#define SC_PICO_SERVER_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_conn.h"

/* the connections served at once (each with its TLS session) */
#define SC_PICO_SERVER_CONNECTIONS 4
/* the connections accepted beyond them, waiting their turn */
#define SC_PICO_SERVER_WAITING 8
/* the HTTPS port */
#define SC_PICO_SERVER_PORT 443
/* a TLS handshake that takes longer is dropped */
#define SC_PICO_SERVER_HANDSHAKE_MS 10000

/* Listens (config must outlive the server: its route, its API). 0, or
 * -1 (lwIP is out of PCBs, or no TLS). */
int32_t sc_pico_server_start(const sc_conn_config* config);

/* Every connection stepped: handshakes, requests, replies, streams,
 * their timers; the waiting ones let in. Every turn of core 0's loop.
 * true: something wants the next turn soon (a stream, a handshake,
 * bytes waiting for room). */
bool sc_pico_server_poll(uint32_t now_ms);

/* The handshakes under way dropped (the certificate changed). */
void sc_pico_server_drop_handshakes(void);

/* the connections in use, and waiting (the status log) */
uint32_t sc_pico_server_in_use(void);
uint32_t sc_pico_server_waiting(void);

#endif
