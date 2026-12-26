/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_session.h"
#include "test/ftest.h"

static const uint8_t RANDOM_A[SC_TOKEN_BYTES] = {
  0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
  0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
};
static const uint8_t RANDOM_B[SC_TOKEN_BYTES] = {
  0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
  0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};
#define TOKEN_A "000102030405060708090a0b0c0d0e0f"
#define TOKEN_B "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"
#define START_MS 1000

static sc_session make_held_by_a_since_start(void) {
  sc_session session;
  char token[SC_TOKEN_TEXT];
  sc_session_init(&session, SC_SESSION_ALIVE_MS);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_A,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_A) == 0);
  return session;
}

static void test_idle_and_released_is_granted(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_release(&session, TOKEN_A, false) == SC_RELEASE_DONE);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
}

static void test_idle_and_gone_30_s_is_granted(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + SC_SESSION_ALIVE_MS, false, false,
                         NULL, RANDOM_B, token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
}

static void test_idle_and_alive_1_ms_before_gone_is_held(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + SC_SESSION_ALIVE_MS - 1, false,
                         false, NULL, RANDOM_B, token) == SC_CLAIM_HELD);
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS));
}

static void test_job_in_progress_and_alive_is_busy(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + 1, true, false, NULL, RANDOM_B,
                         token) == SC_CLAIM_BUSY);
}

static void test_job_in_progress_and_gone_ends_the_job_then_grants(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + SC_SESSION_ALIVE_MS, true, false,
                         NULL, RANDOM_B,
                         token) == SC_CLAIM_END_JOB_THEN_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 1) == false);
  CHECK(sc_session_touch(&session, TOKEN_B, START_MS + 1));
}

static void test_force_on_alive_controller_with_a_job_ends_it_and_grants(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + 1, true, true, NULL, RANDOM_B,
                         token) == SC_CLAIM_END_JOB_THEN_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
}

static void test_force_on_alive_idle_controller_grants_with_no_job_to_end(
  void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + 1, false, true, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
}

static void test_controller_claiming_again_keeps_its_token(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_claim(&session, START_MS + 1, true, false, TOKEN_A, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_A) == 0);
}

static void test_request_keeps_controller_alive_30_s_from_then(void) {
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 20000));
  CHECK(sc_session_is_alive(&session, START_MS + 20000 + 29999));
  CHECK(sc_session_is_alive(&session, START_MS + 20000 + 30000) == false);
}

static void test_viewer_request_does_not_keep_controller_alive(void) {
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 20000));
  CHECK(sc_session_touch(&session, NULL, START_MS + 60000) == false);
  CHECK(sc_session_touch(&session, TOKEN_B, START_MS + 60000) == false);
  CHECK(sc_session_is_alive(&session, START_MS + 60000) == false);
}

static void test_open_stream_keeps_alive_and_close_gives_30_s(void) {
  sc_session session = make_held_by_a_since_start();
  sc_session_stream_opened(&session, TOKEN_A, START_MS);
  CHECK(sc_session_is_alive(&session, START_MS + 3600000));
  sc_session_stream_closed(&session, TOKEN_A, START_MS + 3600000);
  CHECK(sc_session_is_alive(&session, START_MS + 3600000 + 29999));
  CHECK(sc_session_is_alive(&session, START_MS + 3600000 + 30000) == false);
}

static void test_another_tokens_stream_counts_for_nothing(void) {
  sc_session session = make_held_by_a_since_start();
  sc_session_stream_opened(&session, TOKEN_B, START_MS);
  CHECK(sc_session_is_alive(&session, START_MS + 30000) == false);
}

static void test_touch_10_ms_before_clock_wrap_is_gone_29990_ms_after(void) {
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_touch(&session, TOKEN_A, UINT32_MAX - 9));
  CHECK(sc_session_is_alive(&session, 29989));
  CHECK(sc_session_is_alive(&session, 29990) == false);
}

static void test_release(void) {
  sc_session session = make_held_by_a_since_start();
  CHECK(sc_session_release(&session, TOKEN_A, true) == SC_RELEASE_BUSY);
  CHECK(sc_session_release(&session, TOKEN_B, false) ==
        SC_RELEASE_NOT_CONTROLLER);
  CHECK(sc_session_release(&session, NULL, false) == SC_RELEASE_NOT_CONTROLLER);
  CHECK(sc_session_release(&session, TOKEN_A, false) == SC_RELEASE_DONE);
  CHECK(sc_session_is_alive(&session, START_MS) == false);
}

static void test_watchdog_says_gone_once_per_absence_and_only_with_a_job(void) {
  sc_session session = make_held_by_a_since_start();
  bool no_job = false, job = true;
  CHECK(sc_session_check_gone(&session, START_MS + 60000, no_job) == false);
  CHECK(sc_session_check_gone(&session, START_MS + 29999, job) == false);
  CHECK(sc_session_check_gone(&session, START_MS + 30000, job));
  CHECK(sc_session_check_gone(&session, START_MS + 31000, job) == false);
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 40000));
  CHECK(sc_session_check_gone(&session, START_MS + 70000, job));
}

static void test_shorter_alive_ms_is_gone_after_it_and_kept_by_release(void) {
  sc_session session;
  char token[SC_TOKEN_TEXT];
  sc_session_init(&session, 300);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_A,
                         token) == SC_CLAIM_GRANTED);
  CHECK(sc_session_is_alive(&session, START_MS + 299));
  CHECK(sc_session_is_alive(&session, START_MS + 300) == false);
  CHECK(sc_session_check_gone(&session, START_MS + 299, true) == false);
  CHECK(sc_session_check_gone(&session, START_MS + 300, true));
  CHECK(sc_session_release(&session, TOKEN_A, false) == SC_RELEASE_DONE);
  CHECK(session.gone_after_quiet_ms == 300);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(sc_session_claim(&session, START_MS + 300, false, false, NULL, RANDOM_A,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_A) == 0);
}

static sc_claim_result claim_for_b(sc_session* session, uint32_t now_ms,
                                   bool job_in_progress) {
  char token[SC_TOKEN_TEXT];
  return sc_session_claim(session, now_ms, job_in_progress, false, NULL,
                          RANDOM_B, token);
}

static sc_session make_held_by_a_with_a_stream_since_start(void) {
  sc_session session = make_held_by_a_since_start();
  sc_session_stream_opened(&session, TOKEN_A, START_MS);
  return session;
}

static void test_a_stream_and_requests_without_work_hold_control_30_s(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 29000));
  CHECK(claim_for_b(&session, START_MS + 29999, false) == SC_CLAIM_HELD);
  CHECK(claim_for_b(&session, START_MS + 30000, false) == SC_CLAIM_GRANTED);
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 30000) == false);
}

static void test_an_idle_controller_nobody_asks_stays_in_control(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  for(uint32_t ms = START_MS; ms < START_MS + 3600000; ms += 1000)
    sc_session_note_work(&session, ms, false);
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 3600000));
}

static void test_30_s_count_from_the_end_of_the_work(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  uint32_t work_ends_ms = START_MS + 600000;
  sc_session_note_work(&session, work_ends_ms - 900, true);
  sc_session_note_work(&session, work_ends_ms, false);
  sc_session_note_work(&session, work_ends_ms + 1000, false);
  CHECK(claim_for_b(&session, work_ends_ms + 29999, false) == SC_CLAIM_HELD);
  CHECK(claim_for_b(&session, work_ends_ms + 30000, false) == SC_CLAIM_GRANTED);
}

static void test_a_job_of_an_alive_controller_is_busy_however_long(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  CHECK(claim_for_b(&session, START_MS + 3600000, true) == SC_CLAIM_BUSY);
}

static void test_unfinished_work_said_by_the_controller_holds_control(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  sc_session_say_unfinished_work(&session, true);
  sc_session_note_work(&session, START_MS + 600000, false);
  CHECK(claim_for_b(&session, START_MS + 600000, false) == SC_CLAIM_HELD);
  sc_session_say_unfinished_work(&session, false);
  sc_session_note_work(&session, START_MS + 600500, false);
  CHECK(claim_for_b(&session, START_MS + 630499, false) == SC_CLAIM_HELD);
  CHECK(claim_for_b(&session, START_MS + 630500, false) == SC_CLAIM_GRANTED);
}

static void test_unfinished_work_of_a_gone_controller_holds_nothing(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  sc_session_say_unfinished_work(&session, true);
  sc_session_stream_closed(&session, TOKEN_A, START_MS + 600000);
  sc_session_note_work(&session, START_MS + 629999, true);
  CHECK(claim_for_b(&session, START_MS + 629999, false) == SC_CLAIM_HELD);
  sc_session_note_work(&session, START_MS + 630000, true);
  CHECK(claim_for_b(&session, START_MS + 630000, false) == SC_CLAIM_GRANTED);
}

static void test_a_new_controller_and_a_reloaded_one_start_without_work(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_with_a_stream_since_start();
  sc_session_say_unfinished_work(&session, true);
  CHECK(sc_session_claim(&session, START_MS, false, true, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(session.has_unfinished_work == false);
  sc_session_say_unfinished_work(&session, true);
  CHECK(sc_session_claim(&session, START_MS, false, false, TOKEN_B, RANDOM_A,
                         token) == SC_CLAIM_GRANTED);
  CHECK(session.has_unfinished_work == false);
}

static void test_the_second_of_two_claims_at_once_is_held(void) {
  char token[SC_TOKEN_TEXT];
  sc_session session = make_held_by_a_with_a_stream_since_start();
  CHECK(claim_for_b(&session, START_MS + 60000, false) == SC_CLAIM_GRANTED);
  CHECK(sc_session_claim(&session, START_MS + 60000, false, false, TOKEN_A,
                         RANDOM_A, token) == SC_CLAIM_HELD);
  CHECK(sc_session_touch(&session, TOKEN_B, START_MS + 60000));
}

static void test_30_s_count_across_the_clock_wrap(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  sc_session_note_work(&session, UINT32_MAX - 1009, true);
  sc_session_note_work(&session, UINT32_MAX - 9, false);
  CHECK(claim_for_b(&session, 29989, false) == SC_CLAIM_HELD);
  CHECK(claim_for_b(&session, 29990, false) == SC_CLAIM_GRANTED);
}

static void test_a_controller_idle_for_a_whole_clock_turn_stays_idle(void) {
  sc_session session = make_held_by_a_with_a_stream_since_start();
  uint32_t quarter_turn_ms = UINT32_MAX / 4;
  for(uint32_t quarter = 1; quarter <= 4; quarter++)
    sc_session_note_work(&session, START_MS + quarter * quarter_turn_ms, false);
  CHECK(claim_for_b(&session, START_MS + 10, false) == SC_CLAIM_GRANTED);
}

int main(void) {
  test_idle_and_released_is_granted();
  test_idle_and_gone_30_s_is_granted();
  test_idle_and_alive_1_ms_before_gone_is_held();
  test_job_in_progress_and_alive_is_busy();
  test_job_in_progress_and_gone_ends_the_job_then_grants();
  test_shorter_alive_ms_is_gone_after_it_and_kept_by_release();
  test_force_on_alive_controller_with_a_job_ends_it_and_grants();
  test_force_on_alive_idle_controller_grants_with_no_job_to_end();
  test_controller_claiming_again_keeps_its_token();
  test_request_keeps_controller_alive_30_s_from_then();
  test_viewer_request_does_not_keep_controller_alive();
  test_open_stream_keeps_alive_and_close_gives_30_s();
  test_another_tokens_stream_counts_for_nothing();
  test_touch_10_ms_before_clock_wrap_is_gone_29990_ms_after();
  test_release();
  test_watchdog_says_gone_once_per_absence_and_only_with_a_job();
  test_a_stream_and_requests_without_work_hold_control_30_s();
  test_an_idle_controller_nobody_asks_stays_in_control();
  test_30_s_count_from_the_end_of_the_work();
  test_a_job_of_an_alive_controller_is_busy_however_long();
  test_unfinished_work_said_by_the_controller_holds_control();
  test_unfinished_work_of_a_gone_controller_holds_nothing();
  test_a_new_controller_and_a_reloaded_one_start_without_work();
  test_the_second_of_two_claims_at_once_is_held();
  test_30_s_count_across_the_clock_wrap();
  test_a_controller_idle_for_a_whole_clock_turn_stays_idle();
  return TEST_DONE();
}
