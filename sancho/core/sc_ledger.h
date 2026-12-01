/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_LEDGER_H
#define SC_LEDGER_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_task.h"
#include "sc_thread.h"

#define SC_LEDGER_TASKS 4
#define SC_LEDGER_FLAG_ENDED_WHOLE 0x01

typedef struct sc_ledger_record {
  uint32_t boot_id;
  uint32_t strip_label_hash;
  uint16_t task_id_low_16_bits;
  uint16_t first_frame_or_0;
  uint8_t task_kind;
  uint8_t end_state;
  uint8_t end_reason;
  uint8_t flags;
} sc_ledger_record;

typedef struct sc_ledger {
  sc_ledger_record records[SC_LEDGER_TASKS];
  uint32_t oldest_index, record_count;
  uint32_t run_boot_id;
  sc_lock lock;
} sc_ledger;

void sc_ledger_init(sc_ledger* ledger, uint32_t run_boot_id);

void sc_ledger_destroy(sc_ledger* ledger);

void sc_ledger_add(sc_ledger* ledger, const sc_ledger_record* record);

uint32_t sc_ledger_read(sc_ledger* ledger,
                        sc_ledger_record records_oldest_first[SC_LEDGER_TASKS]);

uint32_t sc_ledger_hash_label(const char* label);

#endif
