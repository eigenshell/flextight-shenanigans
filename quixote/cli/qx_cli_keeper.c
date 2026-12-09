/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "qx_cli_keeper.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define EVENT_STREAM_SILENT_AT_MOST_MS 60000
#define AGAIN_AFTER_A_LOST_STREAM_MS 500
#define NS_PER_MS 1000000

static int32_t ignore_events(void* context, const uint8_t* bytes, size_t length,
                             ft_err* error) {
  (void)context;
  (void)bytes;
  (void)length;
  (void)error;
  return 0;
}

static void wait_ms(uint32_t milliseconds) {
  struct timespec pause = {0, (long)milliseconds * NS_PER_MS};
  while(nanosleep(&pause, &pause) != 0 && errno == EINTR) {
  }
}

static void* hold_the_event_stream(void* context) {
  qx_cli_keeper* keeper = context;
  while(qx_cli_is_stop_asked(&keeper->is_stop_asked) == false) {
    ft_err error = {""};
    qx_cli_client_stream(&keeper->client, keeper->events_path,
                         EVENT_STREAM_SILENT_AT_MOST_MS, ignore_events, NULL,
                         &error);
    if(qx_cli_is_stop_asked(&keeper->is_stop_asked) == false) {
      wait_ms(AGAIN_AFTER_A_LOST_STREAM_MS);
    }
  }
  qx_cli_client_close(&keeper->client);
  return NULL;
}

int32_t qx_cli_keeper_start(qx_cli_keeper* keeper,
                            const qx_cli_client* controller, const char* token,
                            ft_err* error) {
  memset(keeper, 0, sizeof *keeper);
  keeper->client = *controller;
  memset(&keeper->client.connection, 0, sizeof keeper->client.connection);
  keeper->client.stop_or_null = &keeper->is_stop_asked;
  keeper->client.on_notice = NULL;
  int written = snprintf(keeper->events_path, sizeof keeper->events_path,
                         "/api/tasks/events?token=%s", token);
  if(written < 0 || (size_t)written >= sizeof keeper->events_path) {
    return ft_fail(error, "the session's token is too long");
  }
  if(pthread_create(&keeper->thread, NULL, hold_the_event_stream, keeper) !=
     0) {
    return ft_fail(error, "no thread to keep the session alive");
  }
  keeper->is_running = true;
  return 0;
}

void qx_cli_keeper_stop(qx_cli_keeper* keeper) {
  if(keeper->is_running == false) return;
  qx_cli_ask_to_stop(&keeper->is_stop_asked);
  pthread_join(keeper->thread, NULL);
  keeper->is_running = false;
}
