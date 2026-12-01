/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200112L

#include "sc_thread.h"

#include <stdint.h>
#include <time.h>

#ifdef SC_LOCK_CHECKS
#include <stdio.h>
#include <stdlib.h>
#endif

#define MS_PER_SECOND 1000
#define NS_PER_MS 1000000L
#define NS_PER_SECOND 1000000000L

#ifdef SC_LOCK_CHECKS
#define NAMED_LOCKS_MAX 64
#define HELD_LOCKS_MAX 4

typedef struct named_lock {
  const sc_lock* lock;
  const char* name;
  sc_lock_nesting nesting;
} named_lock;

static void print_both_names_and_abort(const char* held_name,
                                       const char* taken_name) {
  fprintf(stderr, "sc_lock: %s taken while %s is held\n", taken_name,
          held_name);
  abort();
}

static pthread_mutex_t g_names_lock = PTHREAD_MUTEX_INITIALIZER;
static named_lock g_names[NAMED_LOCKS_MAX];
static sc_lock_failure_function* g_failure = print_both_names_and_abort;
static __thread named_lock g_held[HELD_LOCKS_MAX];
static __thread uint32_t g_held_count;

sc_lock_failure_function* sc_lock_set_failure(
  sc_lock_failure_function* failure) {
  return __atomic_exchange_n(&g_failure, failure, __ATOMIC_SEQ_CST);
}

static named_lock* find_name_locked(const sc_lock* lock) {
  for(uint32_t i = 0; i < NAMED_LOCKS_MAX; i++) {
    if(g_names[i].lock == lock) return &g_names[i];
  }
  return NULL;
}

static void name_lock(const sc_lock* lock, const char* name,
                      sc_lock_nesting nesting) {
  pthread_mutex_lock(&g_names_lock);
  named_lock* entry = find_name_locked(lock);
  if(entry == NULL) entry = find_name_locked(NULL);
  if(entry == NULL) {
    fprintf(stderr, "sc_lock: more than %d locks\n", NAMED_LOCKS_MAX);
    abort();
  }
  entry->lock = lock;
  entry->name = name;
  entry->nesting = nesting;
  pthread_mutex_unlock(&g_names_lock);
}

static void forget_lock_name(const sc_lock* lock) {
  pthread_mutex_lock(&g_names_lock);
  named_lock* entry = find_name_locked(lock);
  if(entry != NULL) entry->lock = NULL;
  pthread_mutex_unlock(&g_names_lock);
}

static named_lock read_lock_name(const sc_lock* lock) {
  named_lock unnamed = {lock, "an unnamed lock", SC_LOCK_HELD_ALONE};
  pthread_mutex_lock(&g_names_lock);
  const named_lock* entry = find_name_locked(lock);
  named_lock found = entry != NULL ? *entry : unnamed;
  pthread_mutex_unlock(&g_names_lock);
  return found;
}

static bool may_take_while_held(const named_lock* taken) {
  if(g_held_count == 0) return true;
  return g_held_count == 1 &&
         g_held[0].nesting == SC_LOCK_SCANNER &&
         taken->nesting == SC_LOCK_MAY_NEST_UNDER_SCANNER;
}

static void note_taken(const sc_lock* lock) {
  named_lock taken = read_lock_name(lock);
  if(may_take_while_held(&taken) == false) {
    sc_lock_failure_function* failure =
      __atomic_load_n(&g_failure, __ATOMIC_SEQ_CST);
    failure(g_held[g_held_count - 1].name, taken.name);
  }
  if(g_held_count < HELD_LOCKS_MAX) g_held[g_held_count++] = taken;
}

static void note_given(const sc_lock* lock) {
  for(uint32_t i = g_held_count; i > 0; i--) {
    if(g_held[i - 1].lock != lock) continue;
    for(uint32_t after = i; after < g_held_count; after++) {
      g_held[after - 1] = g_held[after];
    }
    g_held_count--;
    return;
  }
}
#else
static void name_lock(const sc_lock* lock, const char* name,
                      sc_lock_nesting nesting) {
  (void)lock;
  (void)name;
  (void)nesting;
}

static void forget_lock_name(const sc_lock* lock) { (void)lock; }

static void note_taken(const sc_lock* lock) { (void)lock; }

static void note_given(const sc_lock* lock) { (void)lock; }
#endif

void sc_lock_init(sc_lock* lock, const char* name, sc_lock_nesting nesting) {
  name_lock(lock, name, nesting);
  pthread_mutex_init(&lock->mutex, NULL);
  pthread_condattr_t attributes;
  pthread_condattr_init(&attributes);
  pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
  pthread_cond_init(&lock->changed, &attributes);
  pthread_condattr_destroy(&attributes);
}

void sc_lock_destroy(sc_lock* lock) {
  forget_lock_name(lock);
  pthread_cond_destroy(&lock->changed);
  pthread_mutex_destroy(&lock->mutex);
}

void sc_lock_take(sc_lock* lock) {
  note_taken(lock);
  pthread_mutex_lock(&lock->mutex);
}

void sc_lock_give(sc_lock* lock) {
  note_given(lock);
  pthread_mutex_unlock(&lock->mutex);
}

void sc_lock_wait(sc_lock* lock, uint32_t timeout_ms) {
  struct timespec deadline;
  clock_gettime(CLOCK_MONOTONIC, &deadline);
  deadline.tv_sec += timeout_ms / MS_PER_SECOND;
  uint32_t remainder_below_a_second_ms = timeout_ms % MS_PER_SECOND;
  deadline.tv_nsec += (long)remainder_below_a_second_ms * NS_PER_MS;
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
