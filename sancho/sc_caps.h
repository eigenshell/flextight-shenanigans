/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's long-lived connections, from a fixed pool (the RP2350 has
 * memory for these and no more): one data socket, one controller event
 * stream, two viewers' event streams, and two data sockets upgraded but
 * not yet greeted (no valid hello yet). A controller's kind has one
 * slot and the newest wins: a reload, or a page back from a dropped
 * Wi-Fi, takes over from its old connection, which may not know yet that
 * it is dead (refusing it would lock the page out; an EventSource refused
 * never retries). The viewers' are refused when both are held.
 *
 * Never waits: a taker that finds its kind full is told no and asks
 * again (a controller's kind asks its holder to let go at the first
 * try: sc_caps_is_current turns false, and the holder gives its slot at
 * its next look), until SC_CAPS_TAKE_WAIT_MS. One caller at a time (the
 * API's). */
#ifndef SC_CAPS_H
#define SC_CAPS_H

#include <stdbool.h>
#include <stdint.h>

/* a holder looks whether it still holds its slot at least this often */
#define SC_CAPS_LOOK_MS 1000
/* a taker asks about this long before it is refused (an older holder
 * lets go within one look) */
#define SC_CAPS_TAKE_WAIT_MS 2000

/* What a slot is for. */
typedef enum {
  /* the controller's data socket: 1, the newest wins */
  SC_CAPS_DATA_SOCKET,
  /* the controller's event stream: 1, the newest wins */
  SC_CAPS_CONTROLLER_EVENTS,
  /* a viewer's event stream: 2, a third refused */
  SC_CAPS_VIEWER_EVENTS,
  /* a data socket from its Upgrade to its valid hello: 2, a third
   * refused (anybody may open one: the hello carries the token) */
  SC_CAPS_DATA_PENDING,
  /* how many kinds */
  SC_CAPS_KIND_COUNT
} sc_caps_kind;

/* One held slot. */
typedef struct sc_caps_slot {
  sc_caps_kind kind;
  /* the kind's takeover count when it was taken: a newer taker counts
   * up, and this holder is no longer current */
  uint32_t generation;
  /* held now (sc_caps_give lets go once) */
  bool is_held;
} sc_caps_slot;

typedef struct sc_caps {
  /* slots held per kind; takeovers asked per kind */
  uint32_t held[SC_CAPS_KIND_COUNT];
  uint32_t asked[SC_CAPS_KIND_COUNT];
} sc_caps;

/* The pool, empty. */
void sc_caps_init(sc_caps* caps);

/* A slot of kind into *slot: true, held (give it back with
 * sc_caps_give); false, the kind is full (*slot not held: ask again).
 * is_first: a controller's kind asks its holder to let go. */
bool sc_caps_take(sc_caps* caps, sc_caps_kind kind, bool is_first,
                  sc_caps_slot* slot);

/* Is slot still its holder's? false: a newer taker asked for it; let
 * go now. */
bool sc_caps_is_current(const sc_caps* caps, const sc_caps_slot* slot);

/* Lets go of slot (nothing when not held). */
void sc_caps_give(sc_caps* caps, sc_caps_slot* slot);

#endif
