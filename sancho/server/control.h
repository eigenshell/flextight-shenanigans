/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_CONTROL_H
#define FTWEBD_CONTROL_H

/* Who controls the scanner (spec section 6): sc_session behind one lock,
 * the token checks every request goes through, the controller's event
 * streams, and the watchdog that ends the job (sc_queue_end_job) when a
 * controller has been gone alive_ms during one. Also ftwebd's clocks.
 *
 * Locks, always taken in this order, never the other way: control's
 * (here) -> the queue's (sc_queue_has_job, sc_queue_end_job) -> the
 * ledger's -> the events' (task.h) -> the file lock (task_write_file).
 * Nothing that runs under the queue's lock calls in here. */

#include <stdbool.h>
#include <stdint.h>

#include "sc_queue.h"
#include "sc_session.h"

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

/* A claim's answer. */
typedef struct control_grant {
  /* sc_session_claim's row (END_JOB_THEN_GRANTED: the job was ended) */
  sc_claim_result result;
  /* granted: the token */
  char token[SC_TOKEN_TEXT];
  /* granted: counts the tokens handed out (a new token, a new epoch) */
  uint32_t epoch;
} control_grant;

/* ms from a monotonic clock (wraps after 49 days; differences do not). */
uint32_t control_now_ms(void);

/* control_now_ms as sc_queue's clock (context unused). */
uint32_t control_clock(void* context);

/* Seconds since 1970, sc_queue's wall clock (context unused). */
int64_t control_wall_clock(void* context);

/* Called by the watchdog at each look while no controller is alive (none,
 * or gone alive_ms), whatever the job: the page's unsaved data is let
 * go (outputs' ring). Runs with control's lock held: it may take only a
 * leaf lock. */
typedef void control_gone_function(void);

/* No controller; alive_ms: a controller with no stream and no request
 * this long is gone (SC_SESSION_ALIVE_MS; shorter in the tests); gone:
 * NULL for none. Also publishes the first session event. */
void control_init(sc_queue* queue, uint32_t alive_ms,
                  control_gone_function* gone);

/* alive_ms as given. */
uint32_t control_alive_ms(void);

/* A request's token ("": none): CONTROL_OK keeps the controller alive. */
control_check control_touch(const char* token);

/* POST /api/session: presented ("": none) may be the controller's own,
 * granted again. Ends the job first when the claim says so. A detached
 * job (sc_queue_detach): a plain claim is busy; attach grants control
 * and the job runs on, still detached; force ends it, then grants. 0
 * with grant filled, or -1 when no random bytes could be had. */
int32_t control_claim(const char* presented, bool force, bool attach,
                      control_grant* grant);

/* POST /api/session/detach's answers. */
typedef enum {
  /* the job runs on without the page; there is no controller now */
  CONTROL_DETACHED,
  /* the token is not the controller's (403) */
  CONTROL_DETACH_NOT_CONTROLLER,
  /* sc_queue_detach refused (409; reason says why) */
  CONTROL_DETACH_REFUSED
} control_detach_result;

/* POST /api/session/detach: the controller (token) lets go of its job,
 * which runs on (reason: SC_REASON_MAX). */
control_detach_result control_detach(const char* token,
                                     char reason[SC_REASON_MAX]);

/* DELETE /api/session (a detached job does not hold it). */
sc_release_result control_release(const char* token);

/* An event stream opened with token ("": none). true when it is the
 * controller's: it keeps the controller alive until
 * control_stream_closed (call it on every way out). */
bool control_stream_opened(const char* token);

/* That stream closed. */
void control_stream_closed(const char* token);

/* Starts the watchdog thread. 0, or -1. */
int32_t control_start(void);

/* Stops the watchdog thread and waits for it. */
void control_stop(void);

#endif
