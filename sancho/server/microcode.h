/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_MICROCODE_H
#define FTWEBD_MICROCODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "http.h"
#include "sancho.h"
#include "sc_events.h"
#include "sc_queue.h"
#include "sc_scanner.h"

int32_t microcode_init(const char* state_dir, sc_queue* queue,
                       sc_events* events_told_of_each_change);

sc_scanner_image microcode_image(
  const char* microcode_path_or_null_outliving_the_run,
  sc_message_target message);

sc_scanner_watcher microcode_watcher(void);

void microcode_get(sc_api_reply* reply);

void microcode_post(sc_api_reply* reply, const char* body, size_t length_bytes,
                    bool has_job_read_before_the_call);

#endif
