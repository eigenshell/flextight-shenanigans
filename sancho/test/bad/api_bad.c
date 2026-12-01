/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

void* api_bad_allocate(size_t size) { return malloc(size); }
FILE* api_bad_open(const char* path) { return fopen(path, "rb"); }
int api_bad_lock(pthread_mutex_t* mutex) { return pthread_mutex_lock(mutex); }
