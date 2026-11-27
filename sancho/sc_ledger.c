/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_ledger.h"

#include <stdint.h>
#include <string.h>

/* FNV-1a's 32-bit start value and its prime (the FNV authors' numbers) */
#define FNV_OFFSET_BASIS 2166136261u
#define FNV_PRIME 16777619u

void sc_ledger_init(sc_ledger* ledger, uint32_t boot) {
  memset(ledger->records, 0, sizeof ledger->records);
  ledger->first = 0;
  ledger->count = 0;
  ledger->boot = boot;
  sc_lock_init(&ledger->lock);
}

void sc_ledger_destroy(sc_ledger* ledger) { sc_lock_destroy(&ledger->lock); }

void sc_ledger_add(sc_ledger* ledger, const sc_ledger_record* record) {
  sc_lock_take(&ledger->lock);
  if(ledger->count == SC_LEDGER_TASKS) {
    ledger->first = (ledger->first + 1) % SC_LEDGER_TASKS;
    ledger->count--;
  }
  sc_ledger_record* slot =
    &ledger->records[(ledger->first + ledger->count) % SC_LEDGER_TASKS];
  *slot = *record;
  slot->boot = ledger->boot;
  ledger->count++;
  sc_lock_give(&ledger->lock);
}

uint32_t sc_ledger_read(sc_ledger* ledger,
                        sc_ledger_record records[SC_LEDGER_TASKS]) {
  sc_lock_take(&ledger->lock);
  uint32_t count = ledger->count;
  for(uint32_t index = 0; index < count; index++) {
    records[index] = ledger->records[(ledger->first + index) % SC_LEDGER_TASKS];
  }
  sc_lock_give(&ledger->lock);
  return count;
}

uint32_t sc_ledger_hash_label(const char* label) {
  uint32_t hash = FNV_OFFSET_BASIS;
  for(const char* at = label; *at != 0; at++) {
    /* safe: the byte's value, 0..255 (unsigned char holds every char) */
    hash ^= (uint32_t)(unsigned char)*at;
    /* unsigned: the product wraps at 2^32, as FNV wants */
    hash *= FNV_PRIME;
  }
  return hash;
}
