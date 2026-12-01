/* SPDX-License-Identifier: GPL-2.0-or-later */
/* clock_gettime, pthread_condattr_setclock and pthread_cond_timedwait */
#define _POSIX_C_SOURCE 200112L

#include "sc_thread.h"

#include <stdint.h>
#include <time.h>

#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000L
#define NS_PER_SECOND 1000000000L

void sc_lock_init(sc_lock* lock) {
  pthread_mutex_init(&lock->mutex, NULL);
  /* the waits measure time on the monotonic clock: a wall-clock step
   * (NTP, the user) neither cuts nor stretches them */
  pthread_condattr_t attributes;
  pthread_condattr_init(&attributes);
  pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
  pthread_cond_init(&lock->changed, &attributes);
  pthread_condattr_destroy(&attributes);
}

void sc_lock_destroy(sc_lock* lock) {
  pthread_cond_destroy(&lock->changed);
  pthread_mutex_destroy(&lock->mutex);
}

void sc_lock_take(sc_lock* lock) { pthread_mutex_lock(&lock->mutex); }

void sc_lock_give(sc_lock* lock) { pthread_mutex_unlock(&lock->mutex); }

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
  /* timedwait takes a deadline on the condition's clock (monotonic,
   * sc_lock_init): now + timeout_ms */
  struct timespec deadline;
  clock_gettime(CLOCK_MONOTONIC, &deadline);
  deadline.tv_sec += timeout_ms / MS_PER_SECOND;
  /* safe: the remainder is below MS_PER_SECOND, so it fits a long */
  deadline.tv_nsec += (long)(timeout_ms % MS_PER_SECOND) * NS_PER_MS;
  if(deadline.tv_nsec >= NS_PER_SECOND) {
    deadline.tv_sec++;
    deadline.tv_nsec -= NS_PER_SECOND;
  }
  pthread_cond_timedwait(&lock->changed, &lock->mutex, &deadline);
}

void sc_lock_wake(sc_lock* lock) { pthread_cond_broadcast(&lock->changed); }

static void* run_thread(void* context) {
  sc_thread* thread = context;
  thread->function(thread->argument);
  return NULL;
}

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument) {
  thread->function = function;
  thread->argument = argument;
  if(pthread_create(&thread->thread, NULL, run_thread, thread) != 0) {
    return -1;
  }
  return 0;
}

void sc_thread_join(sc_thread* thread) { pthread_join(thread->thread, NULL); }
