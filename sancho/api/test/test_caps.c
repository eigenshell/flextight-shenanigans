/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>

#include "sc_caps.h"
#include "test/ftest.h"

static sc_caps g_caps;

static void test_a_third_viewer_is_refused_and_asks_no_one(void) {
  sc_caps_slot first, second, third;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &first));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &second));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &third) == false);
  CHECK(third.is_held == false);
  CHECK(sc_caps_is_current(&g_caps, &first) &&
        sc_caps_is_current(&g_caps, &second));
  sc_caps_give(&g_caps, &first);
  sc_caps_give(&g_caps, &first);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, false, &third));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, false, &first) == false);
  sc_caps_give(&g_caps, &second);
  sc_caps_give(&g_caps, &third);
  CHECK(g_caps.slots_held[SC_CAPS_VIEWER_EVENTS] == 0);
}

static void test_a_slot_given_twice_counts_once(void) {
  sc_caps_slot slot;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_VIEWER_EVENTS, true, &slot));
  sc_caps_give(&g_caps, &slot);
  sc_caps_give(&g_caps, &slot);
  CHECK(g_caps.slots_held[SC_CAPS_VIEWER_EVENTS] == 0);
}

static void test_a_third_ungreeted_socket_is_refused(void) {
  sc_caps_slot first, second, third, socket;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &first));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &second));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &third) == false);
  CHECK(sc_caps_is_current(&g_caps, &first) &&
        sc_caps_is_current(&g_caps, &second));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, true, &socket));
  sc_caps_give(&g_caps, &first);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_PENDING, true, &third));
}

static void test_newest_takes_over(void) {
  sc_caps_slot older, newer, stream;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, true, &older));
  CHECK(sc_caps_is_current(&g_caps, &older));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, true, &newer) == false);
  CHECK(sc_caps_is_current(&g_caps, &older) == false);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, false, &newer) == false);
  sc_caps_give(&g_caps, &older);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_DATA_SOCKET, false, &newer));
  CHECK(sc_caps_is_current(&g_caps, &newer));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &stream));
  sc_caps_give(&g_caps, &stream);
  sc_caps_give(&g_caps, &newer);
}

static void test_takeover_asked_once_per_takers_first_try(void) {
  sc_caps_slot held, first, second;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &held));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &first) ==
        false);
  CHECK(g_caps.takeovers_asked[SC_CAPS_CONTROLLER_EVENTS] == 1);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, false, &first) ==
        false);
  CHECK(g_caps.takeovers_asked[SC_CAPS_CONTROLLER_EVENTS] == 1);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &second) ==
        false);
  CHECK(g_caps.takeovers_asked[SC_CAPS_CONTROLLER_EVENTS] == 2);
  CHECK(sc_caps_is_current(&g_caps, &held) == false);
  sc_caps_give(&g_caps, &held);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, false, &second));
}

static void test_controller_takeover_as_a_refused_event_source_never_reconnects(
  void) {
  sc_caps_slot held, newer;
  sc_caps_init(&g_caps);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &held));
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, true, &newer) ==
        false);
  CHECK(sc_caps_is_current(&g_caps, &held) == false);
  sc_caps_give(&g_caps, &held);
  CHECK(sc_caps_take(&g_caps, SC_CAPS_CONTROLLER_EVENTS, false, &newer));
  sc_caps_give(&g_caps, &newer);
}

int main(void) {
  test_controller_takeover_as_a_refused_event_source_never_reconnects();
  test_a_third_viewer_is_refused_and_asks_no_one();
  test_a_slot_given_twice_counts_once();
  test_a_third_ungreeted_socket_is_refused();
  test_newest_takes_over();
  test_takeover_asked_once_per_takers_first_try();
  return TEST_DONE();
}
