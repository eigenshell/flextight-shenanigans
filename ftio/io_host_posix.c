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
#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include "io_host.h"

void io_host_init(void) {
  /* ftwebd reads our stdout: if it goes away mid-scan, writes fail
   * instead of killing the process before the end descriptor */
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
