/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_CAPS_H
#define FTWEBD_CAPS_H

/* ftwebd's long-lived connections, from a fixed pool (the RP2350 has
 * memory for these and no more): one data socket (data_socket.h), one
 * controller event stream, two viewers' event streams, and two data
 * sockets upgraded but not yet greeted (no valid hello yet). A controller's
 * kind has one slot and the newest wins: a reload, or a page back from
 * a dropped Wi-Fi, takes over from its old connection, which may not
 * know yet that it is dead (refusing it would lock the page out; an
 * EventSource refused never retries). The viewers' are refused when
 * both are held. A holder looks at caps_is_current at least every
 * CAPS_LOOK_MS and lets go when it is not; until then the two overlap
 * (the RP2350's pool: one more of each controller kind). */

#include <stdbool.h>
#include <stdint.h>

/* a holder looks whether it still holds its slot (and whether its peer
 * went) at least this often */
#define CAPS_LOOK_MS 1000
/* a taker waits about this long for a slot to free (an older holder
 * lets go within one look) */
#define CAPS_TAKE_WAIT_MS 2000

/* What a slot is for. */
typedef enum {
  /* the controller's data socket: 1, the newest wins */
  CAPS_DATA_SOCKET,
  /* the controller's event stream: 1, the newest wins */
  CAPS_CONTROLLER_EVENTS,
  /* a viewer's event stream: 2, a third refused */
  CAPS_VIEWER_EVENTS,
  /* a data socket from its Upgrade to its valid hello: 2, a third
   * refused (anybody may open one: the hello carries the token) */
  CAPS_DATA_PENDING,
  /* how many kinds */
  CAPS_KIND_COUNT
} caps_kind;

/* One held slot. */
typedef struct caps_slot {
  /* its kind */
  caps_kind kind;
  /* the kind's takeover count when it was taken: a newer taker counts
   * up, and this holder is no longer current */
  uint32_t generation;
  /* held now (caps_give lets go once) */
  bool is_held;
} caps_slot;

/* The pool, empty. Once at start. */
void caps_init(void);

/* A slot of kind into *slot. Full: a controller's kind asks its holder
 * to let go (caps_is_current turns false) and waits for it, a viewer's
 * waits for one to free; about wait_ms at most. true: held (give it
 * back with caps_give); false: refused, *slot not held. */
bool caps_take(caps_kind kind, uint32_t wait_ms, caps_slot* slot);

/* Is slot still its holder's? false: a newer taker asked for it; let
 * go now. */
bool caps_is_current(const caps_slot* slot);

/* Lets go of slot (nothing when not held). */
void caps_give(caps_slot* slot);

#endif
