/* SPDX-License-Identifier: GPL-2.0-or-later */
/* caps.c: the pool's counts (one data socket, one controller stream,
 * two viewers', two sockets not yet greeted), the viewers and the
 * sockets not yet greeted refused when full, a controller kind's
 * newer taker getting the slot once the older lets go, and an older
 * that never lets go asked all the same. */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "caps.h"
#include "sc_thread.h"
#include "test/ftest.h"

/* the older data socket's slot, let go by its own thread */
static caps_slot g_older;

/* the older holder: looks every 10 ms, lets go once it is asked to */
static void let_go_when_asked(void* argument) {
  (void)argument;
  while(caps_is_current(&g_older)) {
    struct timespec pause = {0, 10 * 1000 * 1000};
    nanosleep(&pause, NULL);
  }
  caps_give(&g_older);
}

static void test_viewers(void) {
  caps_slot first, second, third;
  CHECK(caps_take(CAPS_VIEWER_EVENTS, 0, &first));
  CHECK(caps_take(CAPS_VIEWER_EVENTS, 0, &second));
  /* full: refused after the wait, the holders stay theirs */
  CHECK(caps_take(CAPS_VIEWER_EVENTS, 100, &third) == false);
  CHECK(third.is_held == false);
  CHECK(caps_is_current(&first) && caps_is_current(&second));
  caps_give(&first);
  /* given twice: it counts once */
  caps_give(&first);
  CHECK(caps_take(CAPS_VIEWER_EVENTS, 0, &third));
  CHECK(caps_take(CAPS_VIEWER_EVENTS, 0, &first) == false);
  caps_give(&second);
  caps_give(&third);
}

static void test_data_pending(void) {
  caps_slot first, second, third, socket;
  CHECK(caps_take(CAPS_DATA_PENDING, 0, &first));
  CHECK(caps_take(CAPS_DATA_PENDING, 0, &second));
  /* a third not yet greeted: refused, the two stay current */
  CHECK(caps_take(CAPS_DATA_PENDING, 0, &third) == false);
  CHECK(third.is_held == false);
  CHECK(caps_is_current(&first) && caps_is_current(&second));
  /* the data socket's own slot counts apart */
  CHECK(caps_take(CAPS_DATA_SOCKET, 0, &socket));
  /* one greeted (or gone): room for the next */
  caps_give(&first);
  CHECK(caps_take(CAPS_DATA_PENDING, 0, &third));
  caps_give(&socket);
  caps_give(&second);
  caps_give(&third);
}

static void test_newest_takes_over(void) {
  caps_slot newer, stream;
  sc_thread older;
  CHECK(caps_take(CAPS_DATA_SOCKET, 0, &g_older));
  CHECK(caps_is_current(&g_older));
  CHECK(sc_thread_start(&older, let_go_when_asked, NULL) == 0);
  CHECK(caps_take(CAPS_DATA_SOCKET, CAPS_TAKE_WAIT_MS, &newer));
  sc_thread_join(&older);
  CHECK(g_older.is_held == false);
  CHECK(caps_is_current(&newer));
  /* the kinds count apart: the controller's stream is still free */
  CHECK(caps_take(CAPS_CONTROLLER_EVENTS, 0, &stream));
  caps_give(&stream);
  caps_give(&newer);
}

static void test_holder_that_never_lets_go(void) {
  caps_slot held, newer;
  CHECK(caps_take(CAPS_CONTROLLER_EVENTS, 0, &held));
  CHECK(caps_take(CAPS_CONTROLLER_EVENTS, 100, &newer) == false);
  /* asked all the same: it lets go at its next look */
  CHECK(caps_is_current(&held) == false);
  caps_give(&held);
  CHECK(caps_take(CAPS_CONTROLLER_EVENTS, 0, &newer));
  CHECK(caps_is_current(&newer));
  caps_give(&newer);
}

int main(void) {
  caps_init();
  test_viewers();
  test_data_pending();
  test_newest_takes_over();
  test_holder_that_never_lets_go();
  return TEST_DONE();
}
