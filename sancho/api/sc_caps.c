/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_caps.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static const uint32_t SLOTS_PER_KIND[SC_CAPS_KIND_COUNT] = {
  [SC_CAPS_DATA_SOCKET] = 1,
  [SC_CAPS_CONTROLLER_EVENTS] = 1,
  [SC_CAPS_VIEWER_EVENTS] = 2,
  [SC_CAPS_DATA_PENDING] = 2,
};
static const bool FULL_KIND_ASKS_HOLDER_TO_LET_GO[SC_CAPS_KIND_COUNT] = {
  [SC_CAPS_DATA_SOCKET] = true,
  [SC_CAPS_CONTROLLER_EVENTS] = true,
  [SC_CAPS_VIEWER_EVENTS] = false,
  [SC_CAPS_DATA_PENDING] = false,
};

void sc_caps_init(sc_caps* caps) { memset(caps, 0, sizeof *caps); }

bool sc_caps_take(sc_caps* caps, sc_caps_kind kind, bool is_first_try,
                  sc_caps_slot* slot) {
  slot->is_held = false;
  bool is_full = caps->slots_held[kind] >= SLOTS_PER_KIND[kind];
  if(is_full && is_first_try && FULL_KIND_ASKS_HOLDER_TO_LET_GO[kind]) {
    caps->takeovers_asked[kind]++;
  }
  if(is_full) return false;
  caps->slots_held[kind]++;
  slot->kind = kind;
  slot->takeovers_asked_when_taken = caps->takeovers_asked[kind];
  slot->is_held = true;
  return true;
}

bool sc_caps_is_current(const sc_caps* caps, const sc_caps_slot* slot) {
  return slot->takeovers_asked_when_taken == caps->takeovers_asked[slot->kind];
}

void sc_caps_give(sc_caps* caps, sc_caps_slot* slot) {
  if(slot->is_held == false) return;
  caps->slots_held[slot->kind]--;
  slot->is_held = false;
}
