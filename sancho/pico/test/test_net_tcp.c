/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lwip/init.h"
#include "lwip/ip_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/tcp.h"
#include "pico/time.h"
#include "sc_net.h"
#include "sc_pico_net_tcp.h"
#include "test/ftest.h"

#define FIRST_PORT 4430
#define BACKLOG 4
#define RECORDS_MAX 2
#define DELIVERY_ROUNDS 16
#define CLIENT_BYTES (2 * TCP_SND_BUF)
#define READ_BYTES 64
#define REPLY_BYTES 1000
#define US_PER_MS 1000u
#define UNACKNOWLEDGED_TIMEOUT_MS 1000u
#define START_MS 5000u

typedef struct client {
  struct tcp_pcb* pcb;
  bool is_connected;
  bool is_reset;
  bool has_the_server_closed;
  bool is_the_window_kept_shut;
  uint8_t got[CLIENT_BYTES];
  size_t got_length;
} client;

static uint32_t g_now_ms = START_MS;
static uint16_t g_port = FIRST_PORT;
static sc_pico_net_tcp g_tcp;
static sc_pico_net_tcp_connection g_records[RECORDS_MAX];
static sc_net g_net;

absolute_time_t get_absolute_time(void) {
  return (absolute_time_t)g_now_ms * US_PER_MS;
}

uint32_t to_ms_since_boot(absolute_time_t t) {
  return (uint32_t)(t / US_PER_MS);
}

u32_t sys_now(void) { return g_now_ms; }

static err_t on_client_connected(void* arg, struct tcp_pcb* pcb, err_t err) {
  client* peer = arg;
  (void)pcb;
  (void)err;
  peer->is_connected = true;
  return ERR_OK;
}

static err_t on_client_receive(void* arg, struct tcp_pcb* pcb, struct pbuf* p,
                               err_t err) {
  client* peer = arg;
  (void)err;
  if(p == NULL) {
    peer->has_the_server_closed = true;
    return ERR_OK;
  }
  CHECK(peer->got_length + p->tot_len <= sizeof peer->got);
  pbuf_copy_partial(p, peer->got + peer->got_length, p->tot_len, 0);
  peer->got_length += p->tot_len;
  if(peer->is_the_window_kept_shut == false) tcp_recved(pcb, p->tot_len);
  pbuf_free(p);
  return ERR_OK;
}

static void on_client_error(void* arg, err_t err) {
  client* peer = arg;
  (void)err;
  peer->pcb = NULL;
  peer->is_reset = true;
}

static uint32_t loopback_network_order(void) {
  ip_addr_t loopback;
  ip_addr_set_loopback(false, &loopback);
  return ip4_addr_get_u32(ip_2_ip4(&loopback));
}

static void connect_a_client(client* peer) {
  memset(peer, 0, sizeof *peer);
  peer->pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
  CHECK(peer->pcb != NULL);
  tcp_arg(peer->pcb, peer);
  tcp_recv(peer->pcb, on_client_receive);
  tcp_err(peer->pcb, on_client_error);
  ip_addr_t loopback;
  ip_addr_set_loopback(false, &loopback);
  CHECK(tcp_connect(peer->pcb, &loopback, g_port, on_client_connected) ==
        ERR_OK);
}

static void client_sends(client* peer, const char* text) {
  CHECK(tcp_write(peer->pcb, text, (u16_t)strlen(text), TCP_WRITE_FLAG_COPY) ==
        ERR_OK);
  CHECK(tcp_output(peer->pcb) == ERR_OK);
}

static void client_resets(client* peer) {
  struct tcp_pcb* pcb = peer->pcb;
  tcp_err(pcb, NULL);
  tcp_abort(pcb);
  peer->pcb = NULL;
}

static void client_leaves(client* peer) {
  if(peer->pcb != NULL) client_resets(peer);
}

static void deliver(void) {
  for(uint32_t round = 0; round < DELIVERY_ROUNDS; round++) {
    netif_poll_all();
    tcp_fasttmr();
  }
}

static void listen_with(uint32_t record_count) {
  CHECK(record_count <= RECORDS_MAX);
  g_port++;
  CHECK(sc_pico_net_tcp_listen(&g_tcp, g_port, BACKLOG, g_records,
                               record_count) == 0);
  g_net = sc_pico_net_tcp_interface(&g_tcp);
}

static void stop_listening(void) {
  CHECK(tcp_close(g_tcp.listener) == ERR_OK);
  deliver();
}

static bool take(sc_net_handle* handle_out) {
  return g_net.take_accepted_or_false(g_net.context, handle_out);
}

static sc_net_handle take_one(void) {
  sc_net_handle handle = 0;
  CHECK(take(&handle));
  return handle;
}

static sc_pico_net_tcp_connection* record_of(sc_net_handle handle) {
  return (sc_pico_net_tcp_connection*)handle;
}

static bool is_from(sc_net_handle handle, const client* peer) {
  return record_of(handle)->pcb->remote_port == peer->pcb->local_port;
}

static int32_t peek(sc_net_handle handle, uint8_t* byte_out) {
  return g_net.peek_first_byte(g_net.context, handle, byte_out);
}

static int32_t receive(sc_net_handle handle, uint8_t* bytes, size_t n) {
  return g_net.receive(g_net.context, handle, bytes, n);
}

static int32_t send_text(sc_net_handle handle, const char* text) {
  return g_net.send(g_net.context, handle, (const uint8_t*)text, strlen(text));
}

static void send_a_reply(sc_net_handle handle) {
  static uint8_t reply[REPLY_BYTES];
  memset(reply, 'r', sizeof reply);
  CHECK(g_net.send(g_net.context, handle, reply, sizeof reply) ==
        (int32_t)sizeof reply);
  g_net.flush_or_null(g_net.context, handle);
}

static void close_the_server_side(sc_net_handle handle, bool is_graceful) {
  g_net.close(g_net.context, handle, is_graceful);
}

static uint32_t server_pcbs_still_open(void) {
  uint32_t count = 0;
  for(struct tcp_pcb* pcb = tcp_active_pcbs; pcb != NULL; pcb = pcb->next) {
    if(pcb->local_port == g_port) count++;
  }
  return count;
}

static bool is_every_record_free(uint32_t record_count) {
  for(uint32_t index = 0; index < record_count; index++) {
    if(g_records[index].is_used) return false;
  }
  return true;
}

static void test_connections_are_taken_oldest_first_with_their_early_bytes(
  void) {
  listen_with(RECORDS_MAX);
  client first, second;
  connect_a_client(&first);
  connect_a_client(&second);
  deliver();
  CHECK(first.is_connected && second.is_connected);
  client_sends(&first, "hello");
  deliver();
  sc_net_handle older = take_one();
  sc_net_handle newer = take_one();
  sc_net_handle none = 0;
  CHECK(take(&none) == false);
  CHECK(is_from(older, &first));
  CHECK(is_from(newer, &second));
  uint8_t byte = 0;
  CHECK(peek(older, &byte) == 1 && byte == 'h');
  CHECK(peek(newer, &byte) == SC_NET_AGAIN);
  CHECK(record_of(older)->pcb->rcv_wnd == TCP_WND - strlen("hello"));
  uint8_t read[READ_BYTES];
  CHECK(receive(older, read, 2) == 2 && memcmp(read, "he", 2) == 0);
  CHECK(record_of(older)->pcb->rcv_wnd == TCP_WND - strlen("llo"));
  CHECK(receive(older, read, sizeof read) == 3 && memcmp(read, "llo", 3) == 0);
  CHECK(record_of(older)->received_unread == NULL);
  CHECK(record_of(older)->pcb->rcv_wnd == TCP_WND);
  CHECK(receive(older, read, sizeof read) == SC_NET_AGAIN);
  CHECK(g_net.local_ipv4_network_order(g_net.context, older) ==
        loopback_network_order());
  close_the_server_side(older, true);
  close_the_server_side(newer, true);
  CHECK(is_every_record_free(RECORDS_MAX));
  client_leaves(&first);
  client_leaves(&second);
  stop_listening();
}

static void test_a_full_table_resets_the_newcomer(void) {
  listen_with(1);
  client kept, newcomer;
  connect_a_client(&kept);
  connect_a_client(&newcomer);
  deliver();
  CHECK(kept.is_reset == false);
  CHECK(newcomer.is_reset);
  sc_net_handle handle = take_one();
  CHECK(is_from(handle, &kept));
  CHECK(take(&handle) == false);
  close_the_server_side(handle, true);
  client_leaves(&kept);
  stop_listening();
}

static void test_a_reset_before_the_take_frees_the_record(void) {
  listen_with(1);
  client gone, next;
  connect_a_client(&gone);
  deliver();
  client_sends(&gone, "early");
  deliver();
  client_resets(&gone);
  deliver();
  CHECK(is_every_record_free(1));
  sc_net_handle handle = 0;
  CHECK(take(&handle) == false);
  connect_a_client(&next);
  deliver();
  CHECK(next.is_reset == false);
  handle = take_one();
  CHECK(is_from(handle, &next));
  close_the_server_side(handle, true);
  client_leaves(&next);
  stop_listening();
}

static void test_a_reset_after_the_take_is_reported_before_queued_bytes(void) {
  listen_with(1);
  client gone;
  connect_a_client(&gone);
  deliver();
  client_sends(&gone, "GET");
  deliver();
  sc_net_handle handle = take_one();
  client_resets(&gone);
  deliver();
  CHECK(record_of(handle)->is_used);
  CHECK(record_of(handle)->pcb == NULL);
  CHECK(record_of(handle)->received_unread != NULL);
  uint8_t byte = 0;
  CHECK(peek(handle, &byte) == -1);
  uint8_t read[READ_BYTES];
  CHECK(receive(handle, read, sizeof read) == 3 && memcmp(read, "GET", 3) == 0);
  CHECK(receive(handle, read, sizeof read) == -1);
  CHECK(send_text(handle, "late") == -1);
  close_the_server_side(handle, true);
  CHECK(is_every_record_free(1));
  stop_listening();
}

static void test_a_graceful_close_sends_a_fin_and_an_abortive_one_a_reset(
  void) {
  listen_with(RECORDS_MAX);
  client graceful, abortive;
  connect_a_client(&graceful);
  connect_a_client(&abortive);
  deliver();
  sc_net_handle first = take_one();
  sc_net_handle second = take_one();
  CHECK(send_text(first, "bye") == 3);
  g_net.flush_or_null(g_net.context, first);
  close_the_server_side(first, true);
  close_the_server_side(second, false);
  deliver();
  CHECK(graceful.got_length == 3 && memcmp(graceful.got, "bye", 3) == 0);
  CHECK(graceful.has_the_server_closed);
  CHECK(graceful.is_reset == false);
  CHECK(abortive.is_reset);
  CHECK(is_every_record_free(RECORDS_MAX));
  client_leaves(&graceful);
  client_leaves(&abortive);
  stop_listening();
}

static void test_a_graceful_close_with_unread_bytes_still_sends_the_reply(
  void) {
  static const char head[] = "POST /setup/join HTTP/1.1\r\n\r\n";
  listen_with(1);
  client refused;
  connect_a_client(&refused);
  deliver();
  sc_net_handle handle = take_one();
  client_sends(&refused, head);
  client_sends(&refused, "a body the server never reads");
  deliver();
  uint8_t bytes[sizeof head - 1];
  CHECK(receive(handle, bytes, sizeof bytes) == (int32_t)sizeof bytes);
  CHECK(record_of(handle)->received_unread != NULL);
  static uint8_t reply[REPLY_BYTES];
  memset(reply, 'r', sizeof reply);
  CHECK(g_net.send(g_net.context, handle, reply, sizeof reply) ==
        (int32_t)sizeof reply);
  close_the_server_side(handle, true);
  deliver();
  CHECK(refused.got_length == REPLY_BYTES);
  CHECK(refused.has_the_server_closed);
  CHECK(refused.is_reset == false);
  CHECK(is_every_record_free(1));
  client_leaves(&refused);
  stop_listening();
}

static void test_a_graceful_close_to_a_peer_gone_quiet_is_a_reset(void) {
  listen_with(RECORDS_MAX);
  client recent, quiet;
  connect_a_client(&recent);
  connect_a_client(&quiet);
  deliver();
  sc_net_handle recent_handle = take_one();
  sc_net_handle quiet_handle = take_one();
  uint32_t sent_ms = g_now_ms;
  send_a_reply(recent_handle);
  send_a_reply(quiet_handle);
  CHECK(server_pcbs_still_open() == 2);
  g_now_ms = sent_ms + SC_PICO_NET_TCP_NO_ACK_MS_MEANS_THE_PEER_IS_GONE - 1;
  close_the_server_side(recent_handle, true);
  CHECK(server_pcbs_still_open() == 2);
  g_now_ms = sent_ms + SC_PICO_NET_TCP_NO_ACK_MS_MEANS_THE_PEER_IS_GONE;
  close_the_server_side(quiet_handle, true);
  CHECK(server_pcbs_still_open() == 1);
  deliver();
  CHECK(recent.got_length == REPLY_BYTES);
  CHECK(recent.has_the_server_closed);
  CHECK(recent.is_reset == false);
  CHECK(quiet.is_reset);
  client_leaves(&recent);
  client_leaves(&quiet);
  stop_listening();
}

static void test_an_ack_keeps_a_late_graceful_close_graceful(void) {
  listen_with(1);
  client full;
  connect_a_client(&full);
  full.is_the_window_kept_shut = true;
  deliver();
  sc_net_handle handle = take_one();
  static uint8_t lots[TCP_SND_BUF];
  memset(lots, 'x', sizeof lots);
  CHECK(g_net.send(g_net.context, handle, lots, sizeof lots) ==
        (int32_t)sizeof lots);
  g_net.flush_or_null(g_net.context, handle);
  g_now_ms += SC_PICO_NET_TCP_NO_ACK_MS_MEANS_THE_PEER_IS_GONE;
  deliver();
  CHECK(full.got_length > 0 && full.got_length < sizeof lots);
  CHECK(record_of(handle)->pcb->snd_queuelen != 0);
  g_now_ms += SC_PICO_NET_TCP_NO_ACK_MS_MEANS_THE_PEER_IS_GONE - 1;
  close_the_server_side(handle, true);
  CHECK(server_pcbs_still_open() == 1);
  CHECK(full.is_reset == false);
  client_leaves(&full);
  stop_listening();
}

static void test_unacknowledged_data_past_its_timeout_breaks_the_connection(
  void) {
  listen_with(1);
  client stalled;
  connect_a_client(&stalled);
  deliver();
  sc_net_handle handle = take_one();
  g_net.set_unacknowledged_data_timeout(g_net.context, handle,
                                        UNACKNOWLEDGED_TIMEOUT_MS);
  uint32_t sent_ms = g_now_ms;
  send_a_reply(handle);
  uint8_t read[READ_BYTES];
  g_now_ms = sent_ms + UNACKNOWLEDGED_TIMEOUT_MS - 1;
  CHECK(receive(handle, read, sizeof read) == SC_NET_AGAIN);
  g_now_ms = sent_ms + UNACKNOWLEDGED_TIMEOUT_MS;
  CHECK(receive(handle, read, sizeof read) == -1);
  CHECK(peek(handle, read) == -1);
  CHECK(send_text(handle, "more") == -1);
  deliver();
  CHECK(receive(handle, read, sizeof read) == SC_NET_AGAIN);
  CHECK(send_text(handle, "more") == 4);
  close_the_server_side(handle, true);
  client_leaves(&stalled);
  stop_listening();
}

static void test_send_takes_what_the_send_buffer_holds_then_says_again(void) {
  listen_with(1);
  client slow;
  connect_a_client(&slow);
  deliver();
  sc_net_handle handle = take_one();
  static uint8_t lots[TCP_SND_BUF + REPLY_BYTES];
  memset(lots, 'x', sizeof lots);
  CHECK(g_net.send(g_net.context, handle, lots, sizeof lots) == TCP_SND_BUF);
  CHECK(g_net.send(g_net.context, handle, lots, sizeof lots) == SC_NET_AGAIN);
  g_net.flush_or_null(g_net.context, handle);
  deliver();
  CHECK(slow.got_length == TCP_SND_BUF);
  CHECK(g_net.send(g_net.context, handle, lots, REPLY_BYTES) == REPLY_BYTES);
  close_the_server_side(handle, false);
  client_leaves(&slow);
  stop_listening();
}

int main(void) {
  lwip_init();
  test_connections_are_taken_oldest_first_with_their_early_bytes();
  test_a_full_table_resets_the_newcomer();
  test_a_reset_before_the_take_frees_the_record();
  test_a_reset_after_the_take_is_reported_before_queued_bytes();
  test_a_graceful_close_sends_a_fin_and_an_abortive_one_a_reset();
  test_a_graceful_close_with_unread_bytes_still_sends_the_reply();
  test_a_graceful_close_to_a_peer_gone_quiet_is_a_reset();
  test_an_ack_keeps_a_late_graceful_close_graceful();
  test_unacknowledged_data_past_its_timeout_breaks_the_connection();
  test_send_takes_what_the_send_buffer_holds_then_says_again();
  return TEST_DONE();
}
