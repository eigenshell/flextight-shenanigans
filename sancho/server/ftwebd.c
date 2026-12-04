/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ft_version.h"
#include "ftwebd_core.h"
#include "loop.h"
#include "sc_api.h"
#include "sc_events.h"
#include "tls.h"

static const char* g_www = "www";
#ifdef FTWEBD_FAKE
static const char* g_state_dir = "state";
#else
static const char* g_state_dir = "/var/lib/ftwebd";
#endif
#ifndef FTWEBD_FAKE
static bool g_is_tls = true;
#else
static bool g_is_tls = false;
#endif

static void keep_socket_from_child_processes(int s) {
  int fl = fcntl(s, F_GETFD);
  if(fl >= 0) fcntl(s, F_SETFD, fl | FD_CLOEXEC);
}

static int32_t start_tls(const char* tls_dir) {
  return ftwebd_make_directory(tls_dir) != 0 ||
             tls_init_key_and_certificate(tls_dir) != 0
           ? -1
           : 0;
}

static void usage(void) {
  fprintf(stderr,
          "usage: ftwebd [--port 8080] [--www www]\n"
          "              [--microcode file]"
          " [--session-alive-ms 30000]\n"
          "              [--tls-dir .] [--no-tls] [--socket-ping-ms 15000]\n"
          "              [--state-dir /var/lib/ftwebd]\n"
          "       ftwebd --version\n");
}

typedef struct stop_signals {
  sigset_t blocked;
} stop_signals;

typedef struct running_ftwebd {
  stop_signals signals;
} running_ftwebd;

static void stop_and_exit(const running_ftwebd* running) {
  (void)running;
  fprintf(stderr, "ftwebd: stopping\n");
  int32_t parked = ftwebd_stop();
  fprintf(stderr, "ftwebd: stopped%s\n",
          parked == 0 ? "" : " (the park failed)");
  fflush(stdout);
  fflush(stderr);
  exit(parked == 0 ? 0 : 1);
}

static void* wait_for_stop(void* argument) {
  const running_ftwebd* running = argument;
  int signal_number;
  while(sigwait(&running->signals.blocked, &signal_number) != 0) {
  }
  stop_and_exit(running);
  return NULL;
}

static int32_t block_stop_signals(stop_signals* signals) {
  sigemptyset(&signals->blocked);
  sigaddset(&signals->blocked, SIGINT);
  sigaddset(&signals->blocked, SIGTERM);
  return pthread_sigmask(SIG_BLOCK, &signals->blocked, NULL) != 0 ? -1 : 0;
}

static int32_t catch_stop(running_ftwebd* running) {
  pthread_t thread;
  if(pthread_create(&thread, NULL, wait_for_stop, running) != 0) return -1;
  pthread_detach(thread);
  return 0;
}

static int32_t start_ftwebd(const ftwebd_options* options,
                            running_ftwebd* running) {
  if(block_stop_signals(&running->signals) != 0) {
    fprintf(stderr, "ftwebd: cannot block the stop signals\n");
    return -1;
  }
  if(ftwebd_start_modules(options) != 0) return -1;
  if(ftwebd_start_queue() != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  if(catch_stop(running) != 0) {
    fprintf(stderr, "ftwebd: cannot start its threads\n");
    return -1;
  }
  return 0;
}

int main(int argc, char** argv) {
  const char* microcode = NULL;
  const char* tls_dir = ".";
  struct sockaddr_in a;
  socklen_t bound_length;
  int ls;
  int i, port = 8080, one = 1;
  long alive_ms = SC_SESSION_ALIVE_MS;
  long ping_ms = SC_API_SOCKET_PING_MS;
#ifdef FTWEBD_FAKE
  const char* setup_flash = NULL;
  const char* update_dir_or_null = NULL;
#endif

  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ftwebd %s\n", FT_VERSION);
    return 0;
  }
  for(i = 1; i < argc; i++) {
    if(strcmp(argv[i], "--no-tls") == 0) {
      g_is_tls = false;
      continue;
    }
#ifdef FTWEBD_FAKE
    if(strcmp(argv[i], "--tls") == 0) {
      g_is_tls = true;
      continue;
    }
#endif
    if(i + 1 >= argc) {
      usage();
      return 2;
    }
    if(strcmp(argv[i], "--port") == 0)
      port = atoi(argv[++i]);
    else if(strcmp(argv[i], "--www") == 0)
      g_www = argv[++i];
    else if(strcmp(argv[i], "--microcode") == 0)
      microcode = argv[++i];
    else if(strcmp(argv[i], "--session-alive-ms") == 0)
      alive_ms = atol(argv[++i]);
    else if(strcmp(argv[i], "--tls-dir") == 0)
      tls_dir = argv[++i];
    else if(strcmp(argv[i], "--socket-ping-ms") == 0)
      ping_ms = atol(argv[++i]);
    else if(strcmp(argv[i], "--state-dir") == 0)
      g_state_dir = argv[++i];
#ifdef FTWEBD_FAKE
    else if(strcmp(argv[i], "--setup-flash") == 0)
      setup_flash = argv[++i];
    else if(strcmp(argv[i], "--update-dir") == 0)
      update_dir_or_null = argv[++i];
#endif
    else {
      usage();
      return 2;
    }
  }
  if(port < 0 ||
     port > 65535 ||
     alive_ms < 100 ||
     alive_ms > SC_SESSION_ALIVE_MS ||
     ping_ms < 100 ||
     ping_ms > 60000) {
    usage();
    return 2;
  }
  uint32_t checked_alive_ms = (uint32_t)alive_ms;
  uint32_t checked_ping_ms = (uint32_t)ping_ms;
  if(microcode) {
    FILE* f = fopen(microcode, "rb");
    if(!f) {
      fprintf(stderr, "ftwebd: no microcode at %s (--microcode)\n", microcode);
      return 1;
    }
    fclose(f);
  }
  ftwebd_options options;
  memset(&options, 0, sizeof options);
  options.microcode_or_null = microcode;
  options.tls_dir = tls_dir;
  options.start_tls_or_null = g_is_tls ? start_tls : NULL;
  options.start_wake_or_null = loop_init;
  options.wake = loop_wake_hook;
  options.www = g_www;
  options.state_dir = g_state_dir;
  options.alive_ms = checked_alive_ms;
  options.ping_ms = checked_ping_ms;
#ifdef FTWEBD_FAKE
  options.setup_flash_or_null = setup_flash;
  options.update_dir_or_null = update_dir_or_null;
#endif
  running_ftwebd running;
  if(start_ftwebd(&options, &running) != 0) return 1;

  ls = socket(AF_INET, SOCK_STREAM, 0);
  keep_socket_from_child_processes(ls);
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((unsigned short)port);
  bound_length = sizeof a;
  if(bind(ls, (struct sockaddr*)&a, sizeof a) ||
     listen(ls, 16) ||
     getsockname(ls, (struct sockaddr*)&a, &bound_length)) {
    fprintf(stderr, "ftwebd: cannot listen on port %d\n", port);
    stop_and_exit(&running);
  }
  fcntl(ls, F_SETFL, fcntl(ls, F_GETFL) | O_NONBLOCK);
  printf("ftwebd: %s://<this machine>:%d/\n", g_is_tls ? "https" : "http",
         ntohs(a.sin_port));
  fflush(stdout);
  loop_config loop = {ls, g_is_tls, ftwebd_api(), ftwebd_route, ftwebd_tick};
  loop_run(&loop);
  return 0;
}
