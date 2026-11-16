/* SPDX-License-Identifier: GPL-2.0-or-later */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* clock_gettime */
#endif
#ifdef _WIN32
#define _CRT_RAND_S /* rand_s */
#endif
#include "control.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "sc_thread.h"
#include "task.h"

/* the watchdog's checks per alive_ms, at least */
#define WATCHDOG_CHECKS_PER_ALIVE 10
/* ms per second, ns per ms */
#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000

static struct {
  /* guards everything below (and every sc_session call) */
  sc_lock lock;
  /* the session lock itself */
  sc_session session;
  /* the queue whose job a gone controller ends */
  sc_queue* queue;
  /* as given to control_init */
  uint32_t alive_ms;
  control_gone_function* gone;
  /* counts the tokens handed out */
  uint32_t epoch;
  /* the watchdog: asked to stop, running */
  bool is_stop_asked, is_running;
  /* the watchdog thread */
  sc_thread thread;
} C;

uint32_t control_now_ms(void) {
#ifdef _WIN32
  return GetTickCount();
#else
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  /* safe: the ms wrap at 2^32 by design (differences stay right) */
  return (uint32_t)((uint64_t)now.tv_sec * MS_PER_SECOND +
                    (uint64_t)now.tv_nsec / NS_PER_MS);
#endif
}

uint32_t control_clock(void* context) {
  (void)context;
  return control_now_ms();
}

int64_t control_wall_clock(void* context) {
  (void)context;
  return (int64_t)time(NULL);
}

/* A line of ftwebd's own: the log (stderr) and a line event of no
 * task. */
static void say(const char* line) {
  fprintf(stderr, "%s\n", line);
  fflush(stderr);
  task_event_line(0, line);
}

/* The session as an event (lock held). */
static void publish_session(void) {
  task_event_session(C.session.has_controller, C.epoch);
}

void control_init(sc_queue* queue, uint32_t alive_ms,
                  control_gone_function* gone) {
  sc_lock_init(&C.lock);
  C.gone = gone;
  sc_session_init(&C.session, alive_ms);
  C.queue = queue;
  C.alive_ms = alive_ms;
  C.epoch = 0;
  publish_session();
}

uint32_t control_alive_ms(void) { return C.alive_ms; }

control_check control_touch(const char* token) {
  if(token[0] == 0) return CONTROL_NO_TOKEN;
  sc_lock_take(&C.lock);
  bool is_controller = sc_session_touch(&C.session, token, control_now_ms());
  sc_lock_give(&C.lock);
  return is_controller ? CONTROL_OK : CONTROL_WRONG_TOKEN;
}

/* SC_TOKEN_BYTES unpredictable bytes. 0, or -1. */
static int32_t read_random(uint8_t bytes[SC_TOKEN_BYTES]) {
#ifdef _WIN32
  for(uint32_t index = 0; index < SC_TOKEN_BYTES; index++) {
    unsigned int value;
    if(rand_s(&value) != 0) return -1;
    /* safe: one byte of it */
    bytes[index] = (uint8_t)(value & 0xff);
  }
  return 0;
#else
  FILE* file = fopen("/dev/urandom", "rb");
  if(file == NULL) return -1;
  size_t got = fread(bytes, 1, SC_TOKEN_BYTES, file);
  fclose(file);
  return got == SC_TOKEN_BYTES ? 0 : -1;
#endif
}

int32_t control_claim(const char* presented, bool force, bool attach,
                      control_grant* grant) {
  uint8_t bytes[SC_TOKEN_BYTES];
  memset(grant, 0, sizeof *grant);
  if(read_random(bytes) != 0) return -1;
  sc_lock_take(&C.lock);
  char before[SC_TOKEN_TEXT];
  memcpy(before, C.session.token, sizeof before);
  bool had_controller = C.session.has_controller;
  bool has_job = sc_queue_has_job(C.queue);
  bool is_detached = has_job && sc_queue_is_detached(C.queue);
  bool is_own = presented[0] != 0 &&
                sc_session_touch(&C.session, presented, control_now_ms());
  if(is_detached && is_own == false && force == false && attach == false) {
    /* a detached job: watch it (409 busy), attach, or force */
    grant->result = SC_CLAIM_BUSY;
    sc_lock_give(&C.lock);
    return 0;
  }
  if(is_detached && force) {
    sc_queue_end_job(C.queue);
    say("ftwebd: control taken over: the detached job ends");
  }
  /* a detached job is no one's to end: the session sees none */
  if(is_detached) has_job = false;
  grant->result =
    sc_session_claim(&C.session, control_now_ms(), has_job, force,
                     presented[0] != 0 ? presented : NULL, bytes, grant->token);
  bool is_granted = grant->result == SC_CLAIM_GRANTED ||
                    grant->result == SC_CLAIM_END_JOB_THEN_GRANTED;
  if(grant->result == SC_CLAIM_END_JOB_THEN_GRANTED) {
    sc_queue_end_job(C.queue);
    say("ftwebd: control taken over: the job ends");
  }
  bool is_new = is_granted &&
                (had_controller == false || strcmp(before, grant->token) != 0);
  if(is_new) {
    C.epoch++;
    publish_session();
  }
  grant->epoch = C.epoch;
  sc_lock_give(&C.lock);
  return 0;
}

control_detach_result control_detach(const char* token,
                                     char reason[SC_REASON_MAX]) {
  reason[0] = 0;
  sc_lock_take(&C.lock);
  control_detach_result answer = CONTROL_DETACHED;
  if(token[0] == 0 ||
     sc_session_touch(&C.session, token, control_now_ms()) == false) {
    answer = CONTROL_DETACH_NOT_CONTROLLER;
  } else if(sc_queue_detach(C.queue, reason) != 0) {
    answer = CONTROL_DETACH_REFUSED;
  } else {
    /* the page lets go; the job runs on with no controller */
    sc_session_release(&C.session, token, false);
    publish_session();
    say("ftwebd: the job is detached: it runs without the page");
  }
  sc_lock_give(&C.lock);
  return answer;
}

sc_release_result control_release(const char* token) {
  sc_lock_take(&C.lock);
  /* a detached job does not hold the session: an attached page may let
   * go again */
  bool has_job =
    sc_queue_has_job(C.queue) && sc_queue_is_detached(C.queue) == false;
  sc_release_result result = sc_session_release(&C.session, token, has_job);
  if(result == SC_RELEASE_DONE) publish_session();
  sc_lock_give(&C.lock);
  return result;
}

bool control_stream_opened(const char* token) {
  if(token[0] == 0) return false;
  sc_lock_take(&C.lock);
  bool is_controller = sc_session_touch(&C.session, token, control_now_ms());
  if(is_controller) {
    sc_session_stream_opened(&C.session, token, control_now_ms());
  }
  sc_lock_give(&C.lock);
  return is_controller;
}

void control_stream_closed(const char* token) {
  if(token[0] == 0) return;
  sc_lock_take(&C.lock);
  sc_session_stream_closed(&C.session, token, control_now_ms());
  sc_lock_give(&C.lock);
}

/* The watchdog: every period, a controller gone during a job ends it. */
static void watch(void* argument) {
  (void)argument;
  uint32_t period_ms = C.alive_ms / WATCHDOG_CHECKS_PER_ALIVE;
  if(period_ms > CONTROL_WATCHDOG_MS) period_ms = CONTROL_WATCHDOG_MS;
  if(period_ms == 0) period_ms = 1;
  sc_lock_take(&C.lock);
  while(C.is_stop_asked == false) {
    /* a detached job runs on without a controller */
    bool has_job =
      sc_queue_has_job(C.queue) && sc_queue_is_detached(C.queue) == false;
    if(sc_session_check_gone(&C.session, control_now_ms(), has_job)) {
      sc_queue_end_job(C.queue);
      say("ftwebd: the controller is gone: the job ends");
    }
    /* no page to save the data: it goes (a refresh within alive_ms
     * resumes) */
    if(C.gone != NULL &&
       sc_session_is_alive(&C.session, control_now_ms()) == false) {
      C.gone();
    }
    sc_lock_wait(&C.lock, period_ms);
  }
  sc_lock_give(&C.lock);
}

int32_t control_start(void) {
  sc_lock_take(&C.lock);
  C.is_stop_asked = false;
  sc_lock_give(&C.lock);
  if(sc_thread_start(&C.thread, watch, NULL) != 0) return -1;
  C.is_running = true;
  return 0;
}

void control_stop(void) {
  if(C.is_running == false) return;
  sc_lock_take(&C.lock);
  C.is_stop_asked = true;
  sc_lock_wake(&C.lock);
  sc_lock_give(&C.lock);
  sc_thread_join(&C.thread);
  C.is_running = false;
}
