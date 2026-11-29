/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftwebd's one poll loop (the Pico port, Part B5: the Pico's core 0
 * model): every connection's bytes read and written without waiting on
 * any one of them, each connection a state (its TLS's first byte and
 * handshake, a request's head and body, a reply pulled and sent, an
 * event stream asking for its slot, the stream, the data socket), the
 * timers stepped (tick), and the producers on other threads (the
 * executor's events and records, the queue's changes) waking it through
 * a pipe. Its only other threads: the executor (all SCSI: the tasks and
 * the microcode's upload) and the fake's update download. */
#ifndef FTWEBD_LOOP_H
#define FTWEBD_LOOP_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_api.h"
#include "sc_conn.h"

/* a kept connection closes when its next request does not start within
 * this (nor a request's head or body stalls longer) */
#define LOOP_IDLE_MS 30000
/* the connections at once (more wait in the listen queue) */
#define LOOP_CONNECTIONS_MAX 64

/* A request's reply (ftwebd's routes, then Sancho's API; is_plain_on_tls:
 * plain http on the https port, answered with a redirect). */
typedef sc_api_route_result loop_route_function(const sc_conn_request* request,
                                                sc_api_reply* reply);

typedef struct loop_config {
  /* listening, non-blocking */
  int listen_fd;
  /* https on it (plain http there: is_plain_on_tls) */
  bool is_tls;
  /* the API the connections stream from (behind control.c's lock) */
  sc_api* api;
  loop_route_function* route;
  /* the timers' step (the watchdog, the pump), at every turn */
  void (*tick)(void);
} loop_config;

/* The wake pipe. 0, or -1. Once, before anything wakes the loop. */
int loop_init(void);

/* The loop woken from any thread (a byte down its pipe; never waits:
 * safe under any lock, and in a signal handler). */
void loop_wake(void);

/* sc_wake_function's form of loop_wake (context unused). */
void loop_wake_hook(void* context);

/* Serves config's port; never returns. */
void loop_run(const loop_config* config);

#endif
