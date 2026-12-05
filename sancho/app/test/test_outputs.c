/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_outputs.h"
#include "test/ftest.h"

#define FAKE_LOG_LINES_MAX 8
#define FAKE_LOG_LINE_BYTES 256

static char g_fake_log[FAKE_LOG_LINES_MAX][FAKE_LOG_LINE_BYTES];
static int g_fake_log_count;
static sc_events g_events;
static sc_atomic_flag g_abort;

static void fake_log(void* context, const char* line_without_newline) {
  (void)context;
  if(g_fake_log_count < FAKE_LOG_LINES_MAX) {
    snprintf(g_fake_log[g_fake_log_count], FAKE_LOG_LINE_BYTES, "%s",
             line_without_newline);
  }
  g_fake_log_count++;
}

static const sc_platform g_fake_platform = {NULL, NULL, NULL, fake_log,
                                            NULL, NULL, NULL};

static void start_outputs(void) {
  sc_outputs_config config;
  memset(&config, 0, sizeof config);
  sc_events_init(&g_events, 1);
  config.running_scan_abort_flag = &g_abort;
  config.progress_line_events = &g_events;
  config.platform = &g_fake_platform;
  sc_outputs_init(&config);
  g_fake_log_count = 0;
}

static void test_scanner_message_goes_to_the_platform_log(void) {
  start_outputs();
  sc_message_target target = sc_outputs_message_target();
  target.function(target.context, SC_MESSAGE_ERROR, "no scanner answered\n");
  CHECK(g_fake_log_count == 1);
  CHECK(strcmp(g_fake_log[0], "no scanner answered") == 0);
}

static void test_a_message_of_several_lines_logs_each_line(void) {
  start_outputs();
  sc_message_target target = sc_outputs_message_target();
  target.function(target.context, SC_MESSAGE_OUT, "one\ntwo\n");
  CHECK(g_fake_log_count == 2);
  CHECK(strcmp(g_fake_log[0], "one") == 0);
  CHECK(strcmp(g_fake_log[1], "two") == 0);
}

int main(void) {
  test_scanner_message_goes_to_the_platform_log();
  test_a_message_of_several_lines_logs_each_line();
  return TEST_DONE();
}
