/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include "io_host.h"

static void survive_a_closed_stdout_to_send_the_end_descriptor(void) {
  signal(SIGPIPE, SIG_IGN);
}

void io_host_init(void) {
  survive_a_closed_stdout_to_send_the_end_descriptor();
}

static volatile int* g_flag;
static sigset_t g_sigs;

static void* take_signals_so_no_blocking_sg_io_orphans_its_command(void* arg) {
  int sig;
  (void)arg;
  for(;;)
    if(sigwait(&g_sigs, &sig) == 0) *g_flag = 1;
  return NULL;
}

static int block_in_this_and_every_thread_started_later(
  const sigset_t* signals) {
  return pthread_sigmask(SIG_BLOCK, signals, NULL);
}

int32_t io_catch_ctrl_c(volatile int* abort_flag) {
  pthread_t t;
  g_flag = abort_flag;
  sigemptyset(&g_sigs);
  sigaddset(&g_sigs, SIGINT);
  sigaddset(&g_sigs, SIGTERM);
  if(block_in_this_and_every_thread_started_later(&g_sigs) != 0 ||
     pthread_create(&t, NULL,
                    take_signals_so_no_blocking_sg_io_orphans_its_command,
                    NULL) != 0)
    return -1;
  pthread_detach(t);
  return 0;
}

void io_own_exe_path(char exe_path_or_empty[IO_PATH_MAX + 1]) {
  ssize_t n = readlink("/proc/self/exe", exe_path_or_empty, IO_PATH_MAX);
  exe_path_or_empty[n > 0 && n < IO_PATH_MAX ? n : 0] = 0;
}
