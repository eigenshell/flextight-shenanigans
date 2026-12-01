/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_session.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static bool is_controller(const sc_session* session, const char* token) {
  if(session->has_controller == false || token == NULL) return false;
  return strcmp(session->token, token) == 0;
}

static void grant_new_controller(sc_session* session, uint32_t now_ms,
                                 const uint8_t random_bytes[SC_TOKEN_BYTES]) {
  for(uint32_t index = 0; index < SC_TOKEN_BYTES; index++) {
    snprintf(session->token + 2 * index, 3, "%02x", random_bytes[index]);
  }
  session->has_controller = true;
  session->last_seen_ms = now_ms;
  session->open_streams = 0;
  session->is_this_absence_reported = false;
}

void sc_session_init(sc_session* session, uint32_t gone_after_quiet_ms) {
  memset(session, 0, sizeof *session);
  session->gone_after_quiet_ms = gone_after_quiet_ms;
}

static uint32_t ms_elapsed_across_clock_wrap(uint32_t now_ms,
                                             uint32_t then_ms) {
  return now_ms - then_ms;
}

bool sc_session_is_alive(const sc_session* session, uint32_t now_ms) {
  if(session->has_controller == false) return false;
  if(session->open_streams > 0) return true;
  uint32_t quiet_ms =
    ms_elapsed_across_clock_wrap(now_ms, session->last_seen_ms);
  return quiet_ms < session->gone_after_quiet_ms;
}

sc_claim_result sc_session_claim(
  sc_session* session, uint32_t now_ms, bool job_in_progress,
  bool force_take_over, const char* presented_token_or_null,
  const uint8_t random_bytes_for_new_token[SC_TOKEN_BYTES],
  char token_out[SC_TOKEN_TEXT]) {
  sc_claim_result answer = SC_CLAIM_GRANTED;
  if(is_controller(session, presented_token_or_null)) {
    session->last_seen_ms = now_ms;
    session->is_this_absence_reported = false;
  } else if(session->has_controller == false) {
    grant_new_controller(session, now_ms, random_bytes_for_new_token);
  } else if(force_take_over) {
    if(job_in_progress) answer = SC_CLAIM_END_JOB_THEN_GRANTED;
    grant_new_controller(session, now_ms, random_bytes_for_new_token);
  } else if(sc_session_is_alive(session, now_ms)) {
    answer = job_in_progress ? SC_CLAIM_BUSY : SC_CLAIM_HELD;
  } else {
    if(job_in_progress) answer = SC_CLAIM_END_JOB_THEN_GRANTED;
    grant_new_controller(session, now_ms, random_bytes_for_new_token);
  }
  if(answer == SC_CLAIM_GRANTED || answer == SC_CLAIM_END_JOB_THEN_GRANTED) {
    memcpy(token_out, session->token, SC_TOKEN_TEXT);
  }
  return answer;
}

bool sc_session_touch(sc_session* session, const char* token_or_null,
                      uint32_t now_ms) {
  if(is_controller(session, token_or_null) == false) return false;
  session->last_seen_ms = now_ms;
  session->is_this_absence_reported = false;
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
  sc_session_init(session, session->gone_after_quiet_ms);
  return SC_RELEASE_DONE;
}

bool sc_session_check_gone(sc_session* session, uint32_t now_ms,
                           bool job_in_progress) {
  if(job_in_progress == false || session->has_controller == false) {
    return false;
  }
  if(session->is_this_absence_reported ||
     sc_session_is_alive(session, now_ms)) {
    return false;
  }
  session->is_this_absence_reported = true;
  return true;
}
