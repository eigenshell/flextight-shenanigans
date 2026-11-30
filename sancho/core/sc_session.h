/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SESSION_H
#define SC_SESSION_H

/* The session lock: one controlling page at a time. The controller holds
 * a token; it is alive while its event stream is open or it made a
 * request in the last alive_ms (sc_session_init). Another device's claim:
 *
 *   scanner          controller         claim
 *   idle             released, or gone  granted
 *   idle             alive              SC_CLAIM_HELD
 *   job in progress  alive              SC_CLAIM_BUSY
 *   job in progress  gone               the job is ended first, then granted
 *   force                               the job (if any) ended, then granted
 *
 * "job in progress" is the caller's (sc_queue_has_job). The token is a
 * lock, not security. Not thread-safe: the caller serialises the calls
 * (and ends the job itself when told to). Times are ms from the caller's
 * clock (io_now_ms); differences wrap safely. */

#include <stdbool.h>
#include <stdint.h>

/* a controller with no stream open and no request this long is gone
 * (the spec's 30 s; sc_session_init takes it, tests pass less) */
#define SC_SESSION_ALIVE_MS 30000
/* random bytes in a token */
#define SC_TOKEN_BYTES 16
/* a token as text: two hex digits per byte, and the NUL */
#define SC_TOKEN_TEXT (2 * SC_TOKEN_BYTES + 1)

/* What a claim got. */
typedef enum {
  /* the caller is the controller (token_out) */
  SC_CLAIM_GRANTED,
  /* granted, but first the caller must end the job (sc_queue_end_job) */
  SC_CLAIM_END_JOB_THEN_GRANTED,
  /* the scanner is idle and its controller alive (409 held) */
  SC_CLAIM_HELD,
  /* a job is in progress and its controller alive (409 busy) */
  SC_CLAIM_BUSY
} sc_claim_result;

/* What a release did. */
typedef enum {
  /* there is no controller now */
  SC_RELEASE_DONE,
  /* refused: a job is in progress */
  SC_RELEASE_BUSY,
  /* refused: that token is not the controller's */
  SC_RELEASE_NOT_CONTROLLER
} sc_release_result;

/* The lock's state. */
typedef struct sc_session {
  /* someone holds the token */
  bool has_controller;
  /* the controller's token */
  char token[SC_TOKEN_TEXT];
  /* the controller's last request (or stream close) */
  uint32_t last_seen_ms;
  /* the controller's open event streams */
  uint32_t open_streams;
  /* sc_session_check_gone already said true for this absence */
  bool is_gone_reported;
  /* a controller with no stream and no request this long is gone */
  uint32_t alive_ms;
} sc_session;

/* No controller; alive_ms: when one without a stream or a request is
 * gone (SC_SESSION_ALIVE_MS). */
void sc_session_init(sc_session* session, uint32_t alive_ms);

/* Another device (or the controller again) asks for control.
 * now_ms           the clock
 * job_in_progress  any task queued, running or waiting
 * force            the page confirmed a take-over (?force=1)
 * presented_token  the token the caller already has; NULL: none (the
 *                  controller's own token is granted again, unchanged)
 * random_bytes     SC_TOKEN_BYTES fresh random bytes for a new token
 * token_out        receives the token when granted (either granted
 *                  answer)
 * Returns the row of the table at the top of this file. */
sc_claim_result sc_session_claim(sc_session* session, uint32_t now_ms,
                                 bool job_in_progress, bool force,
                                 const char* presented_token,
                                 const uint8_t random_bytes[SC_TOKEN_BYTES],
                                 char token_out[SC_TOKEN_TEXT]);

/* A request arrived with token (NULL: none). true when it is the
 * controller's; that request keeps the controller alive. */
bool sc_session_touch(sc_session* session, const char* token, uint32_t now_ms);

/* The controller (token) opened an event stream; another token: nothing. */
void sc_session_stream_opened(sc_session* session, const char* token,
                              uint32_t now_ms);

/* The controller's (token) event stream closed: it stays alive for
 * alive_ms from now, unless another one is open. */
void sc_session_stream_closed(sc_session* session, const char* token,
                              uint32_t now_ms);

/* true when there is a controller and it is alive at now_ms. */
bool sc_session_is_alive(const sc_session* session, uint32_t now_ms);

/* The controller lets go. */
sc_release_result sc_session_release(sc_session* session, const char* token,
                                     bool job_in_progress);

/* The watchdog (call it every second or so): true, once per absence,
 * when a job is in progress and the controller has been gone
 * alive_ms. The caller then ends the job (sc_queue_end_job). */
bool sc_session_check_gone(sc_session* session, uint32_t now_ms,
                           bool job_in_progress);

#endif
