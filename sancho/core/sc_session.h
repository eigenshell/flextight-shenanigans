/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SESSION_H
#define SC_SESSION_H

#include <stdbool.h>
#include <stdint.h>

#define SC_SESSION_ALIVE_MS 30000
#define SC_TOKEN_BYTES 16
#define SC_TOKEN_TEXT (2 * SC_TOKEN_BYTES + 1)

typedef enum {
  SC_CLAIM_GRANTED,
  SC_CLAIM_END_JOB_THEN_GRANTED,
  SC_CLAIM_HELD,
  SC_CLAIM_BUSY
} sc_claim_result;

typedef enum {
  SC_RELEASE_DONE,
  SC_RELEASE_BUSY,
  SC_RELEASE_NOT_CONTROLLER
} sc_release_result;

typedef struct sc_session {
  bool has_controller;
  char token[SC_TOKEN_TEXT];
  uint32_t last_seen_ms;
  uint32_t last_work_ms;
  uint32_t open_streams;
  bool was_working;
  bool has_unfinished_work;
  bool is_this_absence_reported;
  uint32_t gone_after_quiet_ms;
} sc_session;

void sc_session_init(sc_session* session, uint32_t gone_after_quiet_ms);

sc_claim_result sc_session_claim(
  sc_session* session, uint32_t now_ms, bool job_in_progress,
  bool force_take_over, const char* presented_token_or_null,
  const uint8_t random_bytes_for_new_token[SC_TOKEN_BYTES],
  char token_out[SC_TOKEN_TEXT]);

bool sc_session_touch(sc_session* session, const char* token_or_null,
                      uint32_t now_ms);

void sc_session_stream_opened(sc_session* session, const char* token,
                              uint32_t now_ms);

void sc_session_stream_closed(sc_session* session, const char* token,
                              uint32_t now_ms);

void sc_session_note_work(sc_session* session, uint32_t now_ms,
                          bool is_working);

void sc_session_say_unfinished_work(sc_session* session,
                                    bool has_unfinished_work);

bool sc_session_is_alive(const sc_session* session, uint32_t now_ms);

sc_release_result sc_session_release(sc_session* session, const char* token,
                                     bool job_in_progress);

bool sc_session_check_gone(sc_session* session, uint32_t now_ms,
                           bool job_in_progress);

#endif
