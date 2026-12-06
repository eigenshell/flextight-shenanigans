/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "net_browser.h"
#include "sc_fiber.h"
#include "sc_net.h"
#include "test/ftest.h"

#define NO_CONNECTION (-1)
#define CLOSED_IDS_MAX 256
#define PIECE "abcdefgh"
#define PIECES_PAST_THE_FIRST_CAPACITY 3000
#define BEYOND_EVERY_ID 999
#define ONE_BYTE_PEEKED 1
#define PEER_CLOSED 0
#define BROKEN (-1)

static int32_t g_closed_ids[CLOSED_IDS_MAX];
static uint32_t g_closed_count;
static uint32_t g_output_bytes;
static int32_t g_output_id;
static uint32_t g_wakes;
static sc_net g_net;

void browser_output(int32_t id, const uint8_t* bytes, uint32_t length_bytes) {
  (void)bytes;
  g_output_id = id;
  g_output_bytes += length_bytes;
}

void browser_closed(int32_t id) {
  CHECK(g_closed_count < CLOSED_IDS_MAX);
  g_closed_ids[g_closed_count++] = id;
}

void sc_fiber_wake_all(void) { g_wakes++; }

static void put(int32_t id, const char* text) {
  uint32_t length = (uint32_t)strlen(text);
  uint8_t* space = ftwebd_browser_connection_input_space(id, length);
  CHECK(space != NULL);
  memcpy(space, text, length);
  ftwebd_browser_connection_input_added(id, length);
}

static sc_net_handle take(void) {
  sc_net_handle handle = 0;
  CHECK(g_net.take_accepted_or_false(g_net.context, &handle));
  return handle;
}

static void close_every_connection(void) {
  sc_net_handle handle = 0;
  while(g_net.take_accepted_or_false(g_net.context, &handle)) {
  }
  for(sc_net_handle every = 0; every < NET_BROWSER_CONNECTIONS_MAX; every++)
    g_net.close(g_net.context, every, true);
  g_closed_count = 0;
}

static void test_nothing_opens_before_serving(void) {
  CHECK(ftwebd_browser_connection_open() == NO_CONNECTION);
  net_browser_start_serving();
}

static void test_accepts_come_oldest_first_and_ids_return_only_after_close(
  void) {
  int32_t first = ftwebd_browser_connection_open();
  int32_t second = ftwebd_browser_connection_open();
  CHECK(first == 0 && second == 1);
  sc_net_handle taken = take();
  CHECK(taken == 0);
  g_net.close(g_net.context, taken, true);
  CHECK(g_closed_count == 1 && g_closed_ids[0] == 0);
  int32_t third = ftwebd_browser_connection_open();
  CHECK(third == 0);
  CHECK(take() == 1);
  CHECK(take() == 0);
  sc_net_handle none = 0;
  CHECK(g_net.take_accepted_or_false(g_net.context, &none) == false);
  close_every_connection();
}

static void test_a_page_closing_before_the_accept_reads_as_peer_closed(void) {
  int32_t id = ftwebd_browser_connection_open();
  uint32_t wakes_before = g_wakes;
  ftwebd_browser_connection_close(id);
  CHECK(g_wakes > wakes_before);
  sc_net_handle waiter = take();
  uint8_t byte = 0;
  CHECK(g_net.peek_first_byte(g_net.context, waiter, &byte) == PEER_CLOSED);
  CHECK(net_browser_is_ready(waiter, true, false));
  g_net.close(g_net.context, waiter, true);
  CHECK(g_closed_count == 1 && g_closed_ids[0] == id);
  close_every_connection();
}

static void test_a_waiter_peeks_its_first_byte_without_taking_it(void) {
  int32_t id = ftwebd_browser_connection_open();
  sc_net_handle waiter = take();
  uint8_t byte = 0;
  CHECK(g_net.peek_first_byte(g_net.context, waiter, &byte) == SC_NET_AGAIN);
  put(id, "GET /");
  CHECK(g_net.peek_first_byte(g_net.context, waiter, &byte) == ONE_BYTE_PEEKED);
  CHECK(byte == 'G');
  uint8_t got[8];
  CHECK(g_net.receive(g_net.context, waiter, got, sizeof got) == 5);
  CHECK(memcmp(got, "GET /", 5) == 0);
  close_every_connection();
}

static void test_input_grows_and_compacts_past_its_first_capacity(void) {
  int32_t id = ftwebd_browser_connection_open();
  sc_net_handle handle = take();
  put(id, "GET /api");
  uint8_t start[4];
  CHECK(g_net.receive(g_net.context, handle, start, sizeof start) == 4);
  CHECK(memcmp(start, "GET ", 4) == 0);
  for(uint32_t piece = 0; piece < PIECES_PAST_THE_FIRST_CAPACITY; piece++)
    put(id, PIECE);
  static uint8_t all[PIECES_PAST_THE_FIRST_CAPACITY * sizeof PIECE];
  uint32_t expected = 4 + PIECES_PAST_THE_FIRST_CAPACITY * (sizeof PIECE - 1);
  CHECK(g_net.receive(g_net.context, handle, all, sizeof all) ==
        (int32_t)expected);
  CHECK(memcmp(all, "/api", 4) == 0);
  CHECK(memcmp(all + expected - (sizeof PIECE - 1), PIECE, sizeof PIECE - 1) ==
        0);
  CHECK(g_net.receive(g_net.context, handle, all, 1) == SC_NET_AGAIN);
  close_every_connection();
}

static void test_a_page_close_breaks_sends_and_ends_reads(void) {
  int32_t id = ftwebd_browser_connection_open();
  sc_net_handle handle = take();
  g_output_bytes = 0;
  CHECK(g_net.send(g_net.context, handle, (const uint8_t*)"HTTP", 4) == 4);
  CHECK(g_output_bytes == 4 && g_output_id == id);
  CHECK(net_browser_is_ready(handle, true, false) == false);
  CHECK(net_browser_is_ready(handle, false, true));
  ftwebd_browser_connection_close(id);
  CHECK(ftwebd_browser_connection_input_space(id, 1) == NULL);
  CHECK(net_browser_is_ready(handle, true, false));
  uint8_t byte = 0;
  CHECK(g_net.receive(g_net.context, handle, &byte, 1) == PEER_CLOSED);
  CHECK(g_net.send(g_net.context, handle, (const uint8_t*)"x", 1) == BROKEN);
  close_every_connection();
}

static void test_closing_twice_tells_the_page_once(void) {
  ftwebd_browser_connection_open();
  sc_net_handle handle = take();
  g_net.close(g_net.context, handle, true);
  g_net.close(g_net.context, handle, false);
  CHECK(g_closed_count == 1);
  close_every_connection();
}

static void test_the_open_after_the_last_id_is_refused(void) {
  for(int32_t id = 0; id < NET_BROWSER_CONNECTIONS_MAX; id++)
    CHECK(ftwebd_browser_connection_open() == id);
  CHECK(ftwebd_browser_connection_open() == NO_CONNECTION);
  close_every_connection();
}

static void test_a_handle_beyond_every_id_is_broken(void) {
  uint8_t byte = 0;
  CHECK(g_net.send(g_net.context, BEYOND_EVERY_ID, (const uint8_t*)"x", 1) ==
        BROKEN);
  CHECK(g_net.peek_first_byte(g_net.context, BEYOND_EVERY_ID, &byte) == BROKEN);
  CHECK(net_browser_is_ready(BEYOND_EVERY_ID, true, true) == false);
  g_net.close(g_net.context, BEYOND_EVERY_ID, true);
  CHECK(g_closed_count == 0);
}

int main(void) {
  g_net = net_browser_interface();
  test_nothing_opens_before_serving();
  test_accepts_come_oldest_first_and_ids_return_only_after_close();
  test_a_page_closing_before_the_accept_reads_as_peer_closed();
  test_a_waiter_peeks_its_first_byte_without_taking_it();
  test_input_grows_and_compacts_past_its_first_capacity();
  test_a_page_close_breaks_sends_and_ends_reads();
  test_closing_twice_tells_the_page_once();
  test_the_open_after_the_last_id_is_refused();
  test_a_handle_beyond_every_id_is_broken();
  return TEST_DONE();
}
