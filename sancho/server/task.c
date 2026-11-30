/* SPDX-License-Identifier: GPL-2.0-or-later */
/* task.h: whole-file writes and the local time (the event stream's
 * events are sancho/api/sc_events.c's). */
#ifndef _POSIX_C_SOURCE
/* fileno, fsync */
#define _POSIX_C_SOURCE 200809L
#endif
#include "task.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* every file ftwebd writes goes to path.tmp and is renamed over path:
 * a reader (a GET in flight) has the old file or the new one, whole,
 * never one cut short by the write (the page PUTs strip.preview.job
 * while it polls it). file_mu keeps two writers of one path off one
 * path.tmp; it is taken last */
static pthread_mutex_t file_mu = PTHREAD_MUTEX_INITIALIZER;

/* under file_mu: tmp (closed; rc its write's result) renamed over path,
 * or removed; 0 or -1 */
static int replace(const char* tmp, const char* path, int rc) {
  rc = rc || rename(tmp, path) != 0;
  if(rc) remove(tmp);
  return rc ? -1 : 0;
}

/* f's bytes on the disk, not only in the system's cache: 0 or -1 */
static int sync_file(FILE* f) {
  if(fflush(f) != 0) return -1;
  return fsync(fileno(f)) == 0 ? 0 : -1;
}

/* path.tmp written (synced when is_synced), renamed over path */
static int write_whole(const char* path, const char* b, size_t n,
                       int is_synced) {
  char tmp[420];
  FILE* f;
  int rc;
  if((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) >= sizeof tmp) return -1;
  pthread_mutex_lock(&file_mu);
  f = fopen(tmp, "wb");
  if(!f) {
    pthread_mutex_unlock(&file_mu);
    return -1;
  }
  rc = fwrite(b, 1, n, f) != n;
  if(is_synced) rc |= sync_file(f) != 0;
  rc |= fclose(f) != 0;
  rc = replace(tmp, path, rc);
  pthread_mutex_unlock(&file_mu);
  return rc;
}

int task_write_file(const char* path, const char* b, size_t n) {
  return write_whole(path, b, n, 0);
}

int task_sync_file(const char* path, const char* b, size_t n) {
  return write_whole(path, b, n, 1);
}

static pthread_mutex_t time_mu = PTHREAD_MUTEX_INITIALIZER;

int task_local_time(time_t when, struct tm* out) {
  pthread_mutex_lock(&time_mu);
  struct tm* local = localtime(&when);
  if(local != NULL) *out = *local;
  pthread_mutex_unlock(&time_mu);
  if(local == NULL) {
    memset(out, 0, sizeof *out);
    return -1;
  }
  return 0;
}
