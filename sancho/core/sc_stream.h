/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_STREAM_H
#define SC_STREAM_H

#include <stdbool.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_thread.h"

#define SC_FLOOD_DEPTH 8

#define SC_FLOOD_NO_HOOK_LINE (-1)

typedef int32_t sc_line_sink(void* context, const uint8_t* line,
                             uint32_t line_bytes);

typedef void sc_flood_report(void* report_context, int64_t kept_lines,
                             int64_t total_lines, bool has_failed,
                             bool is_full_line);

typedef int64_t sc_flood_hook(int64_t kept_line_on_an_empty_read_queue,
                              uint32_t elapsed_ms);

typedef struct sc_flood {
  sc_line_sink* sink;
  void* sink_context;
  sc_flood_report* report;
  void* report_context;
  sc_flood_hook* hook;
  sc_atomic_flag* abort;
  const sc_message_target* message;
} sc_flood;

int64_t sc_read_flood(io_scanner_handle scanner, int64_t total_lines,
                      uint16_t line_bytes, const sc_flood* flood);

#endif
