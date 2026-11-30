/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.sh's negative sample for posix/ (make contract): a seam's
 * function and one public name more, which sc_thread.h does not declare
 * and the Pico would not give. Never linked. */
#include <pthread.h>

void sc_lock_take(pthread_mutex_t* mutex);
int sc_thread_count(void);

static int thread_count;

void sc_lock_take(pthread_mutex_t* mutex) {
  pthread_mutex_lock(mutex);
  thread_count++;
}

int sc_thread_count(void) { return thread_count; }
