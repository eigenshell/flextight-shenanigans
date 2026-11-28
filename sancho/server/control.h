/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_CONTROL_H
#define FTWEBD_CONTROL_H

/* Sancho's API (sc_api.h: the routes, the session lock of spec section
 * 6) behind one lock (the loop calls in, and so does the fake's update
 * download): every request routed, every
 * token check, the controller's event streams, the data socket, and
 * the watchdog's tick (a controller gone alive_ms during a job ends it).
 * Also ftwebd's clocks.
 *
 * Locks, always taken in this order, never the other way: control's
 * (here) -> the queue's (sc_queue_has_job, sc_queue_end_job) -> the
 * ledger's -> the focus map's -> the events' (sc_events.h) -> the file
 * lock (task_write_file). Nothing that runs under the queue's lock calls
 * in here. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_api.h"

/* the watchdog looks at least this often (and 10 times per alive_ms) */
#define CONTROL_WATCHDOG_MS 1000

/* What a request's token is. */
typedef enum {
  /* the controller's (the request kept it alive) */
  CONTROL_OK,
  /* none sent (401) */
  CONTROL_NO_TOKEN,
  /* not the controller's (403) */
  CONTROL_WRONG_TOKEN
} control_check;

/* ms from a monotonic clock (wraps after 49 days; differences do not). */
uint32_t control_now_ms(void);

/* control_now_ms as sc_queue's clock (context unused). */
uint32_t control_clock(void* context);

/* Serves api (sc_api_init'd; it must outlive control). */
void control_init(sc_api* api);

/* the API's alive_ms */
uint32_t control_alive_ms(void);

/* The request's reply (sc_api_route), under the lock. */
sc_api_route_result control_route(const sc_api_request* request,
                                  sc_api_reply* reply);

/* GET /api/tasks/events: sc_api_open_events under the lock. */
bool control_open_events(const sc_api_request* request, uint32_t waited_ms,
                         sc_api_reply* reply);

/* A reply whose state is the API's (an event stream) pulled, or ended,
 * under the lock. */
int32_t control_pull(sc_api_reply* reply, char* out, size_t capacity);
void control_end_reply(sc_api_reply* reply);

/* The data socket's calls (sc_api_socket_*) under the lock. */
sc_api_socket* control_socket_open(void);
void control_socket_received(sc_api_socket* socket, const uint8_t* bytes,
                             size_t n);
int32_t control_socket_pull(sc_api_socket* socket, uint8_t* out,
                            size_t capacity);
void control_socket_end(sc_api_socket* socket);

/* A request's token ("": none): CONTROL_OK keeps the controller alive. */
control_check control_touch(const char* token);

/* The watchdog's step, at every turn of the loop: the API's tick at
 * most every CONTROL_WATCHDOG_MS (and 10 times per alive_ms). */
void control_tick(void);

#endif
