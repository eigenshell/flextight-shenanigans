/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef _WIN32
/* clock_gettime, pthread_condattr_setclock and pthread_cond_timedwait */
#define _POSIX_C_SOURCE 200112L
#endif

#include "sc_thread.h"

#include <stdint.h>

#ifndef _WIN32
#include <time.h>
#endif

#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000L
#define NS_PER_SECOND 1000000000L

void sc_lock_init(sc_lock* lock) {
#ifdef _WIN32
  InitializeCriticalSection(&lock->section);
#else
  pthread_mutex_init(&lock->mutex, NULL);
  /* the waits measure time on the monotonic clock: a wall-clock step
   * (NTP, the user) neither cuts nor stretches them */
  pthread_condattr_t attributes;
  pthread_condattr_init(&attributes);
  pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
  pthread_cond_init(&lock->changed, &attributes);
  pthread_condattr_destroy(&attributes);
#endif
}

void sc_lock_destroy(sc_lock* lock) {
#ifdef _WIN32
  DeleteCriticalSection(&lock->section);
#else
  pthread_cond_destroy(&lock->changed);
  pthread_mutex_destroy(&lock->mutex);
#endif
}

void sc_lock_take(sc_lock* lock) {
#ifdef _WIN32
  EnterCriticalSection(&lock->section);
#else
  pthread_mutex_lock(&lock->mutex);
#endif
}

void sc_lock_give(sc_lock* lock) {
#ifdef _WIN32
  LeaveCriticalSection(&lock->section);
#else
  pthread_mutex_unlock(&lock->mutex);
#endif
}

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
#ifdef _WIN32
  uint32_t sleep_ms =
    timeout_ms < SC_LOCK_POLL_MS ? timeout_ms : SC_LOCK_POLL_MS;
  LeaveCriticalSection(&lock->section);
  Sleep(sleep_ms);
  EnterCriticalSection(&lock->section);
#else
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
#endif
}

void sc_lock_wake(sc_lock* lock) {
#ifdef _WIN32
  /* waiters poll (SC_LOCK_POLL_MS) */
  (void)lock;
#else
  pthread_cond_broadcast(&lock->changed);
#endif
}

#ifdef _WIN32
static DWORD WINAPI run_thread(LPVOID context) {
  sc_thread* thread = context;
  thread->function(thread->argument);
  return 0;
}
#else
static void* run_thread(void* context) {
  sc_thread* thread = context;
  thread->function(thread->argument);
  return NULL;
}
#endif

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument) {
  thread->function = function;
  thread->argument = argument;
#ifdef _WIN32
  thread->handle = CreateThread(NULL, 0, run_thread, thread, 0, NULL);
  if(thread->handle == NULL) return -1;
#else
  if(pthread_create(&thread->thread, NULL, run_thread, thread) != 0) {
    return -1;
  }
#endif
  return 0;
}

void sc_thread_join(sc_thread* thread) {
#ifdef _WIN32
  WaitForSingleObject(thread->handle, INFINITE);
  CloseHandle(thread->handle);
  thread->handle = NULL;
#else
  pthread_join(thread->thread, NULL);
#endif
}
