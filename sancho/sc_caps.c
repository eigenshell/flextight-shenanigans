/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_caps.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* slots per kind (sc_caps_kind's order) */
static const uint32_t LIMIT[SC_CAPS_KIND_COUNT] = {1, 1, 2, 2};
/* a full kind asks its holder to let go (the controller's kinds) or
 * refuses (the viewers', the sockets not yet greeted) */
static const bool IS_TAKEOVER[SC_CAPS_KIND_COUNT] = {true, true, false, false};

void sc_caps_init(sc_caps* caps) { memset(caps, 0, sizeof *caps); }

bool sc_caps_take(sc_caps* caps, sc_caps_kind kind, bool is_first,
                  sc_caps_slot* slot) {
  slot->is_held = false;
  bool is_full = caps->held[kind] >= LIMIT[kind];
  if(is_full && is_first && IS_TAKEOVER[kind]) caps->asked[kind]++;
  if(is_full) return false;
  caps->held[kind]++;
  slot->kind = kind;
  slot->generation = caps->asked[kind];
  slot->is_held = true;
  return true;
}

bool sc_caps_is_current(const sc_caps* caps, const sc_caps_slot* slot) {
  return slot->generation == caps->asked[slot->kind];
}

void sc_caps_give(sc_caps* caps, sc_caps_slot* slot) {
  if(slot->is_held == false) return;
  caps->held[slot->kind]--;
  slot->is_held = false;
}
