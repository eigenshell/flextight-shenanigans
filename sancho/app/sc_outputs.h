/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_OUTPUTS_H
#define SC_OUTPUTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_faulty_pixels.h"
#include "sancho.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_platform.h"
#include "sc_queue.h"

typedef struct sc_outputs_test_knobs {
  bool is_every_record_acked_at_once;
  uint32_t scan_number_to_cut_short_or_zero;
  uint64_t image_lines_kept_in_the_cut_scan;
} sc_outputs_test_knobs;

typedef struct sc_outputs_config {
  sc_atomic_flag* running_scan_abort_flag;
  sc_events* progress_line_events;
  const sc_platform* platform;
  sc_outputs_test_knobs test_knobs;
} sc_outputs_config;

void sc_outputs_init(const sc_outputs_config* config);

void sc_outputs_change_faulty_pixels(const ft_defects* for_the_next_task,
                                     const char* scanner_id_or_empty);

sc_data* sc_outputs_data_ring(void);

sc_queue_outputs sc_outputs_for_queue(void);

sc_message_target sc_outputs_message_target(void);

bool sc_outputs_take_the_stall_status_wish(void);

#endif
