/* SPDX-License-Identifier: GPL-2.0-or-later */
/* caps.h */
#include "caps.h"

#include "sc_thread.h"

/* a waiting taker looks again at least this often */
#define WAIT_SLICE_MS 50

/* slots per kind (caps_kind's order) */
static const uint32_t g_limit[CAPS_KIND_COUNT] = {1, 1, 2, 2};
/* a full kind asks its holder to let go (the controller's kinds) or
 * refuses (the viewers', the sockets not yet greeted) */
static const bool g_is_takeover[CAPS_KIND_COUNT] = {true, true, false, false};

/* guards the counts below */
static sc_lock g_lock;
/* slots held per kind */
static uint32_t g_held[CAPS_KIND_COUNT];
/* takeovers asked per kind (caps_slot.generation) */
static uint32_t g_asked[CAPS_KIND_COUNT];

void caps_init(void) { sc_lock_init(&g_lock); }

bool caps_take(caps_kind kind, uint32_t wait_ms, caps_slot* slot) {
  slot->is_held = false;
  sc_lock_take(&g_lock);
  if(g_held[kind] >= g_limit[kind] && g_is_takeover[kind]) g_asked[kind]++;
  /* sc_lock_wait may return early (a give of any kind wakes it): each
   * wake counts a whole slice, so the wait is at most wait_ms */
  for(uint32_t waited_ms = 0;
      g_held[kind] >= g_limit[kind] && waited_ms < wait_ms;
      waited_ms += WAIT_SLICE_MS) {
    sc_lock_wait(&g_lock, WAIT_SLICE_MS);
  }
  bool is_taken = g_held[kind] < g_limit[kind];
  if(is_taken) {
    g_held[kind]++;
    slot->kind = kind;
    slot->generation = g_asked[kind];
    slot->is_held = true;
  }
  sc_lock_give(&g_lock);
  return is_taken;
}

bool caps_is_current(const caps_slot* slot) {
  sc_lock_take(&g_lock);
  bool is_current = slot->generation == g_asked[slot->kind];
  sc_lock_give(&g_lock);
  return is_current;
}

void caps_give(caps_slot* slot) {
  if(slot->is_held == false) return;
  sc_lock_take(&g_lock);
  g_held[slot->kind]--;
  sc_lock_wake(&g_lock);
  sc_lock_give(&g_lock);
  slot->is_held = false;
}
