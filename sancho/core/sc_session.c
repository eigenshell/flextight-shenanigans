/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_session.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Is token the controller's? */
static bool is_controller(const sc_session* session, const char* token) {
  if(session->has_controller == false || token == NULL) return false;
  return strcmp(session->token, token) == 0;
}

/* A new controller with a token made from random_bytes. */
static void grant_new(sc_session* session, uint32_t now_ms,
                      const uint8_t random_bytes[SC_TOKEN_BYTES]) {
  for(uint32_t index = 0; index < SC_TOKEN_BYTES; index++) {
    snprintf(session->token + 2 * index, 3, "%02x", random_bytes[index]);
  }
  session->has_controller = true;
  session->last_seen_ms = now_ms;
  session->open_streams = 0;
  session->is_gone_reported = false;
}

void sc_session_init(sc_session* session, uint32_t alive_ms) {
  memset(session, 0, sizeof *session);
  session->alive_ms = alive_ms;
}

bool sc_session_is_alive(const sc_session* session, uint32_t now_ms) {
  if(session->has_controller == false) return false;
  if(session->open_streams > 0) return true;
  /* unsigned: the difference is right across the clock's wrap */
  uint32_t quiet_ms = now_ms - session->last_seen_ms;
  return quiet_ms < session->alive_ms;
}

sc_claim_result sc_session_claim(sc_session* session, uint32_t now_ms,
                                 bool job_in_progress, bool force,
                                 const char* presented_token,
                                 const uint8_t random_bytes[SC_TOKEN_BYTES],
                                 char token_out[SC_TOKEN_TEXT]) {
  sc_claim_result answer = SC_CLAIM_GRANTED;
  if(is_controller(session, presented_token)) {
    session->last_seen_ms = now_ms;
    session->is_gone_reported = false;
  } else if(session->has_controller == false) {
    grant_new(session, now_ms, random_bytes);
  } else if(force) {
    if(job_in_progress) answer = SC_CLAIM_END_JOB_THEN_GRANTED;
    grant_new(session, now_ms, random_bytes);
  } else if(sc_session_is_alive(session, now_ms)) {
    answer = job_in_progress ? SC_CLAIM_BUSY : SC_CLAIM_HELD;
  } else {
    if(job_in_progress) answer = SC_CLAIM_END_JOB_THEN_GRANTED;
    grant_new(session, now_ms, random_bytes);
  }
  if(answer == SC_CLAIM_GRANTED || answer == SC_CLAIM_END_JOB_THEN_GRANTED) {
    memcpy(token_out, session->token, SC_TOKEN_TEXT);
  }
  return answer;
}

bool sc_session_touch(sc_session* session, const char* token, uint32_t now_ms) {
  if(is_controller(session, token) == false) return false;
  session->last_seen_ms = now_ms;
  session->is_gone_reported = false;
  return true;
}

void sc_session_stream_opened(sc_session* session, const char* token,
                              uint32_t now_ms) {
  if(sc_session_touch(session, token, now_ms)) session->open_streams++;
}

void sc_session_stream_closed(sc_session* session, const char* token,
                              uint32_t now_ms) {
  if(is_controller(session, token) == false) return;
  if(session->open_streams > 0) session->open_streams--;
  session->last_seen_ms = now_ms;
}

sc_release_result sc_session_release(sc_session* session, const char* token,
                                     bool job_in_progress) {
  if(is_controller(session, token) == false) return SC_RELEASE_NOT_CONTROLLER;
  if(job_in_progress) return SC_RELEASE_BUSY;
  sc_session_init(session, session->alive_ms);
  return SC_RELEASE_DONE;
}

bool sc_session_check_gone(sc_session* session, uint32_t now_ms,
                           bool job_in_progress) {
  if(job_in_progress == false || session->has_controller == false) {
    return false;
  }
  if(session->is_gone_reported || sc_session_is_alive(session, now_ms)) {
    return false;
  }
  session->is_gone_reported = true;
  return true;
}
