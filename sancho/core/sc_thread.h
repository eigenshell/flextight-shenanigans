/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_THREAD_H
#define SC_THREAD_H

#include <stdbool.h>
#include <stdint.h>

typedef enum sc_lock_nesting {
  SC_LOCK_HELD_ALONE,
  SC_LOCK_MAY_NEST_UNDER_SCANNER,
  SC_LOCK_SCANNER
} sc_lock_nesting;

#ifdef SC_THREAD_PICO
#include <pico/mutex.h>

typedef struct sc_lock {
  mutex_t mutex;
  uint32_t wake_count;
} sc_lock;

typedef struct sc_thread {
  void (*function)(void* argument);
  void* argument;
} sc_thread;
#elif defined(SC_THREAD_BROWSER)
typedef struct sc_lock {
  const char* name;
  sc_lock_nesting nesting;
  bool is_held;
  int32_t holder_fiber;
  uint32_t waiting_count;
  uint32_t wake_count;
} sc_lock;

typedef struct sc_thread {
  void (*function)(void* argument);
  void* argument;
  int32_t fiber;
  bool is_finished;
} sc_thread;
#elif defined(SC_THREAD_WINDOWS)
typedef struct sc_lock {
  void* slim_reader_writer_lock;
  void* condition_variable;
} sc_lock;

typedef struct sc_thread {
  void (*function)(void* argument);
  void* argument;
  void* thread_handle;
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

typedef struct sc_atomic_flag {
  int32_t value;
} sc_atomic_flag;

static inline void sc_atomic_flag_set(sc_atomic_flag* flag) {
  __atomic_store_n(&flag->value, 1, __ATOMIC_SEQ_CST);
}

static inline void sc_atomic_flag_clear(sc_atomic_flag* flag) {
  __atomic_store_n(&flag->value, 0, __ATOMIC_SEQ_CST);
}

static inline bool sc_atomic_flag_is_set(const sc_atomic_flag* flag) {
  return __atomic_load_n(&flag->value, __ATOMIC_SEQ_CST) != 0;
}

void sc_lock_init(sc_lock* lock, const char* name, sc_lock_nesting nesting);

void sc_lock_destroy(sc_lock* lock);

void sc_lock_take(sc_lock* lock);

void sc_lock_give(sc_lock* lock);

void sc_lock_wait(sc_lock* held_lock, uint32_t timeout_ms_or_earlier);

void sc_lock_wake(sc_lock* held_lock);

#ifdef SC_LOCK_CHECKS
typedef void sc_lock_failure_function(const char* held_name,
                                      const char* taken_name);

sc_lock_failure_function* sc_lock_set_failure(
  sc_lock_failure_function* failure);
#endif

int32_t sc_thread_start(sc_thread* thread, void (*function)(void* argument),
                        void* argument);

void sc_thread_join(sc_thread* thread);

#endif
