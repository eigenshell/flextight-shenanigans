/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_THREAD_H
#define SC_THREAD_H

/* A lock with a wake-up, and one thread: the seam a port without
 * pthreads (the RP2350) implements. No heap: the caller holds the
 * structs. */

#include <pthread.h>
#include <stdint.h>

/* A mutex and its "something changed" signal. */
typedef struct sc_lock {
  /* the mutex */
  pthread_mutex_t mutex;
  /* broadcast by sc_lock_wake */
  pthread_cond_t changed;
} sc_lock;

/* One thread running function(argument). */
typedef struct sc_thread {
  /* what the thread runs */
  void (*function)(void* argument);
  /* handed to function */
  void* argument;
  /* the thread */
  pthread_t thread;
} sc_thread;

/* Makes lock ready. */
void sc_lock_init(sc_lock* lock);

/* Frees what sc_lock_init took. */
void sc_lock_destroy(sc_lock* lock);

/* Takes the lock (waits for it). */
void sc_lock_take(sc_lock* lock);

/* Gives it back. */
void sc_lock_give(sc_lock* lock);

/* With the lock held: gives it up until sc_lock_wake or timeout_ms,
 * then takes it again. May return early: the caller looks at what it
 * waits for and waits again. */
void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms);

/* Wakes every sc_lock_wait on lock (call it with the lock held). */
void sc_lock_wake(sc_lock* lock);

/* Starts thread running function(argument). 0, or -1 when it did not
 * start. */
int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument);

/* Waits until the thread has finished. */
void sc_thread_join(sc_thread* thread);

#endif
