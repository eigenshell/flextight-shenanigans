/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_CAPS_H
#define SC_CAPS_H

#include <stdbool.h>
#include <stdint.h>

#define SC_CAPS_LOOK_MS 1000
#define SC_CAPS_TAKE_WAIT_MS (2 * SC_CAPS_LOOK_MS)

typedef enum {
  SC_CAPS_DATA_SOCKET,
  SC_CAPS_CONTROLLER_EVENTS,
  SC_CAPS_VIEWER_EVENTS,
  SC_CAPS_DATA_PENDING,
  SC_CAPS_KIND_COUNT
} sc_caps_kind;

typedef struct sc_caps_slot {
  sc_caps_kind kind;
  uint32_t takeovers_asked_when_taken;
  bool is_held;
} sc_caps_slot;

typedef struct sc_caps {
  uint32_t slots_held[SC_CAPS_KIND_COUNT];
  uint32_t takeovers_asked[SC_CAPS_KIND_COUNT];
} sc_caps;

void sc_caps_init(sc_caps* caps);

bool sc_caps_take(sc_caps* caps, sc_caps_kind kind, bool is_first_try,
                  sc_caps_slot* slot);

bool sc_caps_is_current(const sc_caps* caps, const sc_caps_slot* slot);

void sc_caps_give(sc_caps* caps, sc_caps_slot* slot);

#endif
