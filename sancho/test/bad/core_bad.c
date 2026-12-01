/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

void io_host_init(void);

int core_bad(const char* path, int value) {
  FILE* file = fopen(path, "wb");
  if(file == NULL) exit(1);
  fprintf(file, "%d %ld\n", value, (long)time(NULL));
  return fclose(file);
}

void* core_bad_allocate(size_t size) { return malloc(size); }
void core_bad_release(void* memory) { free(memory); }
int core_bad_lock(pthread_mutex_t* mutex) { return pthread_mutex_lock(mutex); }
void core_bad_host(void) { io_host_init(); }
