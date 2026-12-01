/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_ledger.h"

#include <stdint.h>
#include <string.h>

#define FNV_OFFSET_BASIS 2166136261u
#define FNV_PRIME 16777619u

void sc_ledger_init(sc_ledger* ledger, uint32_t run_boot_id) {
  memset(ledger->records, 0, sizeof ledger->records);
  ledger->oldest_index = 0;
  ledger->record_count = 0;
  ledger->run_boot_id = run_boot_id;
  sc_lock_init(&ledger->lock);
}

void sc_ledger_destroy(sc_ledger* ledger) { sc_lock_destroy(&ledger->lock); }

void sc_ledger_add(sc_ledger* ledger, const sc_ledger_record* record) {
  sc_lock_take(&ledger->lock);
  if(ledger->record_count == SC_LEDGER_TASKS) {
    ledger->oldest_index = (ledger->oldest_index + 1) % SC_LEDGER_TASKS;
    ledger->record_count--;
  }
  sc_ledger_record* slot =
    &ledger->records[(ledger->oldest_index + ledger->record_count) %
                     SC_LEDGER_TASKS];
  *slot = *record;
  slot->boot_id = ledger->run_boot_id;
  ledger->record_count++;
  sc_lock_give(&ledger->lock);
}

uint32_t sc_ledger_read(
  sc_ledger* ledger, sc_ledger_record records_oldest_first[SC_LEDGER_TASKS]) {
  sc_lock_take(&ledger->lock);
  uint32_t count = ledger->record_count;
  for(uint32_t index = 0; index < count; index++) {
    records_oldest_first[index] =
      ledger->records[(ledger->oldest_index + index) % SC_LEDGER_TASKS];
  }
  sc_lock_give(&ledger->lock);
  return count;
}

static uint32_t fnv1a_mix_byte(uint32_t hash, uint8_t byte) {
  return (hash ^ byte) * FNV_PRIME;
}

uint32_t sc_ledger_hash_label(const char* label) {
  uint32_t hash = FNV_OFFSET_BASIS;
  const unsigned char* label_bytes = (const unsigned char*)label;
  for(const unsigned char* at = label_bytes; *at != 0; at++) {
    hash = fnv1a_mix_byte(hash, *at);
  }
  return hash;
}
