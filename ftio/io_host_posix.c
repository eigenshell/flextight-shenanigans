/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * io_host_posix.c — ftio's host utilities on Linux (io_host.h). The
 * device paths are in io_scsi_posix.c, with the probe that uses them.
 *
 * Ctrl+C: a signal that arrives during a blocking SG_IO orphans the
 * command (io_scsi_posix.c), so io_catch_ctrl_c blocks SIGINT and
 * SIGTERM in every thread and one thread takes them with sigwait().
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "io_host.h"

/* the last failure of io_replace_file / io_disk_free_bytes */
static int g_errno;

void io_host_init(void) {
  /* ftwebd reads our stdout: if it goes away mid-scan, writes fail
   * (as on Windows) instead of killing the process before the end
   * descriptor */
  signal(SIGPIPE, SIG_IGN);
}

static volatile int* g_flag;
static sigset_t g_sigs;

static void* sig_thread(void* arg) {
  int sig;
  (void)arg;
  for(;;)
    if(sigwait(&g_sigs, &sig) == 0) *g_flag = 1;
  return NULL;
}

int32_t io_catch_ctrl_c(volatile int* flag) {
  pthread_t t;
  g_flag = flag;
  sigemptyset(&g_sigs);
  sigaddset(&g_sigs, SIGINT);
  sigaddset(&g_sigs, SIGTERM);
  /* before any other thread starts: they inherit the mask */
  if(pthread_sigmask(SIG_BLOCK, &g_sigs, NULL) != 0 ||
     pthread_create(&t, NULL, sig_thread, NULL) != 0)
    return -1;
  pthread_detach(t);
  return 0;
}

void io_own_exe_path(char exe[IO_PATH_MAX + 1]) {
  ssize_t n = readlink("/proc/self/exe", exe, IO_PATH_MAX);
  exe[n > 0 && n < IO_PATH_MAX ? n : 0] = 0;
}

int32_t io_replace_file(const char* tmp, const char* path) {
  if(rename(tmp, path) == 0) return 0;
  g_errno = errno;
  return -1;
}

int32_t io_disk_free_bytes(const char* dir, double* bytes) {
  struct statvfs s;
  if(statvfs(dir ? dir : ".", &s) < 0) {
    g_errno = errno;
    return -1;
  }
  *bytes = (double)s.f_bavail * (double)s.f_frsize;
  return 0;
}

const char* io_os_error_text(void) {
  static char buf[96];
  sprintf(buf, "errno %d: %.60s", g_errno, strerror(g_errno));
  return buf;
}
