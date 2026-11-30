/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.sh's negative sample for core/ (make contract): one call of each
 * kind a core unit must not make (heap, files, stdio streams, the clock,
 * exit), a platform call past the sc_thread.h seam and one of ftio's
 * host side (io_host.h), not its SCSI seam. Never linked. */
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

/* each call in a function of its own so none is optimised away */
void* core_bad_allocate(size_t size) { return malloc(size); }
void core_bad_release(void* memory) { free(memory); }
int core_bad_lock(pthread_mutex_t* mutex) { return pthread_mutex_lock(mutex); }
void core_bad_host(void) { io_host_init(); }
