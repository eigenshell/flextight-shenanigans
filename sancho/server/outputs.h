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
  volatile int* running_scan_abort_flag;
  sc_events* progress_line_events;
} outputs_config;

void outputs_init(const outputs_config* config);

sc_data* outputs_data_ring(void);

sc_queue_outputs outputs_for_queue(void);

void outputs_message(sc_message_stream stream, const char* text);

#endif
