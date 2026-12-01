/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pthread.h>

void sc_lock_take(pthread_mutex_t* mutex);
int sc_thread_count(void);

static int thread_count;

void sc_lock_take(pthread_mutex_t* mutex) {
  pthread_mutex_lock(mutex);
  thread_count++;
}

int sc_thread_count(void) { return thread_count; }
