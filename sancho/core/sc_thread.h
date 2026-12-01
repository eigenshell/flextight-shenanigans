/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_THREAD_H
#define SC_THREAD_H

#include <stdint.h>

#ifdef SC_THREAD_PICO
#include <pico/mutex.h>

typedef struct sc_lock {
  mutex_t mutex;
} sc_lock;

typedef struct sc_thread {
  void (*function)(void* argument);
  void* argument;
} sc_thread;
#else
#include <pthread.h>

typedef struct sc_lock {
  pthread_mutex_t mutex;
  pthread_cond_t changed;
} sc_lock;

typedef struct sc_thread {
  void (*function)(void* argument);
  void* argument;
  pthread_t thread;
} sc_thread;
#endif

void sc_lock_init(sc_lock* lock);

void sc_lock_destroy(sc_lock* lock);

void sc_lock_take(sc_lock* lock);

void sc_lock_give(sc_lock* lock);

void sc_lock_wait(sc_lock* held_lock, uint32_t timeout_ms_or_earlier);

void sc_lock_wake(sc_lock* held_lock);

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument);

void sc_thread_join(sc_thread* thread);

#endif
