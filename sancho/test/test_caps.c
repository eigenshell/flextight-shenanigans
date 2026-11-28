/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_caps: the pool's counts (one data socket, one controller stream,
 * two viewers', two sockets not yet greeted), the viewers and the
 * sockets not yet greeted refused when full, a controller kind's newer
 * taker asking the older to let go at its first try and getting the
 * slot once it did, and a holder that never lets go asked all the
 * same. */
#include <stdbool.h>
#include <stdint.h>

#include "sc_caps.h"
#include "test/ftest.h"

static sc_caps g_caps;

static void test_viewers(void) {
  sc_caps_slot first, second, third;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &first));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &second));
  /* full: refused, the holders stay current (a viewer's kind asks no
   * one to let go) */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &third) == false);
  CHECK(third.is_held == false);
  CHECK(sc_caps_is_current(&g_caps, &first) &&
        sc_caps_is_current(&g_caps, &second));
  sc_caps_give(&g_caps, &first);
  /* given twice: it counts once */
  sc_caps_give(&g_caps, &first);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, false, &third));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, false, &first) == false);
  sc_caps_give(&g_caps, &second);
  sc_caps_give(&g_caps, &third);
  CHECK(g_caps.held[SC_CAPS_VIEWER_EVENTS] == 0);
}

static void test_data_pending(void) {
  sc_caps_slot first, second, third, socket;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &first));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &second));
  /* a third not yet greeted: refused, the two stay current */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &third) == false);
  CHECK(sc_caps_is_current(&g_caps, &first) &&
        sc_caps_is_current(&g_caps, &second));
  /* the data socket's own slot counts apart */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, true, &socket));
  /* one greeted (or gone): room for the next */
  sc_caps_give(&g_caps, &first);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &third));
}

static void test_newest_takes_over(void) {
  sc_caps_slot older, newer, stream;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, true, &older));
  CHECK(sc_caps_is_current(&g_caps, &older));
  /* the first try asks the older to let go and is told no */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, true, &newer) == false);
  CHECK(sc_caps_is_current(&g_caps, &older) == false);
  /* asked again before it let go: no; after: the slot, current */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, false, &newer) == false);
  sc_caps_give(&g_caps, &older);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, false, &newer));
  CHECK(sc_caps_is_current(&g_caps, &newer));
  /* the kinds count apart: the controller's stream is still free */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &stream));
  sc_caps_give(&g_caps, &stream);
  sc_caps_give(&g_caps, &newer);
}

static void test_holder_that_never_lets_go(void) {
  sc_caps_slot held, first, second;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &held));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &first) ==
        false);
  /* asked once per taker's first try, never again by its retries */
  CHECK(g_caps.asked[SC_CAPS_CONTROLLER_EVENTS] == 1);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, false, &first) ==
        false);
  CHECK(g_caps.asked[SC_CAPS_CONTROLLER_EVENTS] == 1);
  /* a second taker asks again */
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &second) ==
        false);
  CHECK(g_caps.asked[SC_CAPS_CONTROLLER_EVENTS] == 2);
  CHECK(sc_caps_is_current(&g_caps, &held) == false);
  sc_caps_give(&g_caps, &held);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, false, &second));
}

int main(void) {
  test_viewers();
  test_data_pending();
  test_newest_takes_over();
  test_holder_that_never_lets_go();
  return TEST_DONE();
}
