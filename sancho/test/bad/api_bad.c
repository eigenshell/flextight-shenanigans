/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.sh's negative sample for api/ (make contract): what a Linux
 * file put in api/ would call, heap, files and a lock past the
 * sc_thread.h seam. Never linked. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

/* each call in a function of its own so none is optimised away */
void* api_bad_allocate(size_t size) { return malloc(size); }
FILE* api_bad_open(const char* path) { return fopen(path, "rb"); }
int api_bad_lock(pthread_mutex_t* mutex) { return pthread_mutex_lock(mutex); }
