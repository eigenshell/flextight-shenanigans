/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pthread.h>
#include <stdio.h>

void io_host_init(void);

int app_bad(const char* path, int value) {
  FILE* file = fopen(path, "wb");
  fprintf(file, "%d\n", value);
  return fclose(file);
}

int app_bad_lock(pthread_mutex_t* mutex) { return pthread_mutex_lock(mutex); }
void app_bad_host(void) { io_host_init(); }
