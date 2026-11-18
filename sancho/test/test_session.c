/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_session: every row of the claim table (spec section 6), force,
 * expiry at SC_SESSION_ALIVE_MS, streams, release, the watchdog. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_session.h"
#include "test/ftest.h"

/* two devices' random bytes: 00 01 .. 0f and f0 f1 .. ff */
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

/* a session with device A in control since START_MS */
static sc_session make_held(void) {
  sc_session session;
  char token[SC_TOKEN_TEXT];
  sc_session_init(&session, SC_SESSION_ALIVE_MS);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_A,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_A) == 0);
  return session;
}

static void test_table(void) {
  char token[SC_TOKEN_TEXT];
  /* idle, released: granted */
  sc_session session = make_held();
  CHECK(sc_session_release(&session, TOKEN_A, false) == SC_RELEASE_DONE);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);

  /* idle, gone 30 s: granted */
  session = make_held();
  CHECK(sc_session_claim(&session, START_MS + SC_SESSION_ALIVE_MS, false, false,
                         NULL, RANDOM_B, token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);

  /* idle, alive: held (1 ms before it would be gone) */
  session = make_held();
  CHECK(sc_session_claim(&session, START_MS + SC_SESSION_ALIVE_MS - 1, false,
                         false, NULL, RANDOM_B, token) == SC_CLAIM_HELD);
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS));

  /* job in progress, alive: busy */
  session = make_held();
  CHECK(sc_session_claim(&session, START_MS + 1, true, false, NULL, RANDOM_B,
                         token) == SC_CLAIM_BUSY);

  /* job in progress, gone 30 s: the job is ended first, then granted */
  session = make_held();
  CHECK(sc_session_claim(&session, START_MS + SC_SESSION_ALIVE_MS, true, false,
                         NULL, RANDOM_B,
                         token) == SC_CLAIM_END_JOB_THEN_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
  /* the old token is no longer the controller's */
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 1) == false);
  CHECK(sc_session_touch(&session, TOKEN_B, START_MS + 1));
}

static void test_force(void) {
  char token[SC_TOKEN_TEXT];
  /* alive, a job: force ends it and grants */
  sc_session session = make_held();
  CHECK(sc_session_claim(&session, START_MS + 1, true, true, NULL, RANDOM_B,
                         token) == SC_CLAIM_END_JOB_THEN_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
  /* alive, idle: force grants, no job to end */
  session = make_held();
  CHECK(sc_session_claim(&session, START_MS + 1, false, true, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_B) == 0);
  /* the controller claiming again keeps its token */
  session = make_held();
  CHECK(sc_session_claim(&session, START_MS + 1, true, false, TOKEN_A, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_A) == 0);
}

static void test_alive(void) {
  /* a request keeps it alive for 30 s from then */
  sc_session session = make_held();
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 20000));
  CHECK(sc_session_is_alive(&session, START_MS + 20000 + 29999));
  CHECK(sc_session_is_alive(&session, START_MS + 20000 + 30000) == false);
  /* a viewer's request (no token, another token) does not */
  CHECK(sc_session_touch(&session, NULL, START_MS + 60000) == false);
  CHECK(sc_session_touch(&session, TOKEN_B, START_MS + 60000) == false);
  CHECK(sc_session_is_alive(&session, START_MS + 60000) == false);

  /* an open stream keeps it alive however long */
  session = make_held();
  sc_session_stream_opened(&session, TOKEN_A, START_MS);
  CHECK(sc_session_is_alive(&session, START_MS + 3600000));
  /* closed: 30 s from the close */
  sc_session_stream_closed(&session, TOKEN_A, START_MS + 3600000);
  CHECK(sc_session_is_alive(&session, START_MS + 3600000 + 29999));
  CHECK(sc_session_is_alive(&session, START_MS + 3600000 + 30000) == false);
  /* another token's stream counts for nothing */
  session = make_held();
  sc_session_stream_opened(&session, TOKEN_B, START_MS);
  CHECK(sc_session_is_alive(&session, START_MS + 30000) == false);

  /* the clock wraps: touched 10 ms before the wrap, gone 29990 ms
   * after it */
  session = make_held();
  CHECK(sc_session_touch(&session, TOKEN_A, UINT32_MAX - 9));
  CHECK(sc_session_is_alive(&session, 29989));
  CHECK(sc_session_is_alive(&session, 29990) == false);
}

static void test_release(void) {
  sc_session session = make_held();
  CHECK(sc_session_release(&session, TOKEN_A, true) == SC_RELEASE_BUSY);
  CHECK(sc_session_release(&session, TOKEN_B, false) ==
        SC_RELEASE_NOT_CONTROLLER);
  CHECK(sc_session_release(&session, NULL, false) == SC_RELEASE_NOT_CONTROLLER);
  CHECK(sc_session_release(&session, TOKEN_A, false) == SC_RELEASE_DONE);
  CHECK(sc_session_is_alive(&session, START_MS) == false);
}

static void test_watchdog(void) {
  sc_session session = make_held();
  /* no job: never */
  CHECK(sc_session_check_gone(&session, START_MS + 60000, false) == false);
  /* a job, alive: not yet */
  CHECK(sc_session_check_gone(&session, START_MS + 29999, true) == false);
  /* gone: once */
  CHECK(sc_session_check_gone(&session, START_MS + 30000, true));
  CHECK(sc_session_check_gone(&session, START_MS + 31000, true) == false);
  /* back, then gone again: once more */
  CHECK(sc_session_touch(&session, TOKEN_A, START_MS + 40000));
  CHECK(sc_session_check_gone(&session, START_MS + 70000, true));
}

/* a shorter alive_ms (ftwebd's --session-alive-ms): gone after it, and
 * a release keeps it */
static void test_short_alive(void) {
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
  CHECK(session.alive_ms == 300);
  CHECK(sc_session_claim(&session, START_MS, false, false, NULL, RANDOM_B,
                         token) == SC_CLAIM_GRANTED);
  CHECK(sc_session_claim(&session, START_MS + 300, false, false, NULL, RANDOM_A,
                         token) == SC_CLAIM_GRANTED);
  CHECK(strcmp(token, TOKEN_A) == 0);
}

int main(void) {
  test_table();
  test_short_alive();
  test_force();
  test_alive();
  test_release();
  test_watchdog();
  return TEST_DONE();
}
