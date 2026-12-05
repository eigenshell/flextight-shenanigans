/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_OUTPUTS_H
#define FTWEBD_OUTPUTS_H

#include <stddef.h>
#include <stdint.h>

#include "sancho.h"
#include "sc_data.h"
#include "sc_events.h"
#include "sc_queue.h"

typedef struct outputs_config {
  sc_atomic_flag* running_scan_abort_flag;
  sc_events* progress_line_events;
  bool is_scan_failed_once_the_page_keeps_the_scanner_waiting;
} outputs_config;

void outputs_init(const outputs_config* config);

sc_data* outputs_data_ring(void);

sc_queue_outputs outputs_for_queue(void);

sc_message_target outputs_message_target(void);

#endif
