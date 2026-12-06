/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_SCANNER_H
#define SC_PICO_SCANNER_H

#include <stdint.h>

#include "sancho.h"
#include "sc_microcode.h"
#include "sc_queue.h"

int32_t sc_pico_scanner_start(const sc_microcode_config* microcode,
                              sc_message_target message, sc_queue* queue,
                              const sc_queue_config* queue_config);

#endif
