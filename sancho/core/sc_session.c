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
  session->last_work_ms = now_ms;
  session->was_working = false;
  session->has_unfinished_work = false;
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

static bool has_worked_lately(const sc_session* session, uint32_t now_ms) {
  return ms_elapsed_across_clock_wrap(now_ms, session->last_work_ms) <
         session->gone_after_quiet_ms;
}

void sc_session_note_work(sc_session* session, uint32_t now_ms,
                          bool is_working) {
  bool works_now = is_working || session->has_unfinished_work;
  if(works_now || session->was_working) {
    session->last_work_ms = now_ms;
  } else if(has_worked_lately(session, now_ms) == false) {
    uint32_t idle_even_after_a_whole_clock_turn_ms =
      now_ms - session->gone_after_quiet_ms;
    session->last_work_ms = idle_even_after_a_whole_clock_turn_ms;
  }
  session->was_working = works_now;
}

void sc_session_say_unfinished_work(sc_session* session,
                                    bool has_unfinished_work) {
  session->has_unfinished_work = has_unfinished_work;
}

sc_claim_result sc_session_claim(
  sc_session* session, uint32_t now_ms, bool job_in_progress,
  bool force_take_over, const char* presented_token_or_null,
  const uint8_t random_bytes_for_new_token[SC_TOKEN_BYTES],
  char token_out[SC_TOKEN_TEXT]) {
  sc_claim_result answer = SC_CLAIM_GRANTED;
  bool is_alive = sc_session_is_alive(session, now_ms);
  if(is_controller(session, presented_token_or_null)) {
    session->last_seen_ms = now_ms;
    session->is_this_absence_reported = false;
    session->has_unfinished_work = false;
  } else if(session->has_controller == false) {
    grant_new_controller(session, now_ms, random_bytes_for_new_token);
  } else if(force_take_over) {
    if(job_in_progress) answer = SC_CLAIM_END_JOB_THEN_GRANTED;
    grant_new_controller(session, now_ms, random_bytes_for_new_token);
  } else if(is_alive && job_in_progress) {
    answer = SC_CLAIM_BUSY;
  } else if(is_alive && has_worked_lately(session, now_ms)) {
    answer = SC_CLAIM_HELD;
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
