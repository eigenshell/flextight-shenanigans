/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_net_tcp.h"

#include <pico/time.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lwip/err.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "sc_net.h"

#define LWIP_U16_COUNT_MAX 0xffffu
#define ONE_BYTE_PEEKED 1
#define FIRST_BYTE_OFFSET 0
#define NO_LOCAL_IPV4 0u

_Static_assert(SC_PICO_FULL_SEND_WINDOWS_AT_ONCE* TCP_SND_BUF +
                   SC_PICO_HEAP_LEFT_FOR_ACKS_AND_CONTROL <=
                 MEM_SIZE,
               "lwIP's heap holds the full send windows and the control "
               "packets; one more bulk sender waits on ERR_MEM in send");

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static sc_pico_net_tcp_connection* connection_of(sc_net_handle handle) {
  return (sc_pico_net_tcp_connection*)handle;
}

static sc_net_handle handle_of(sc_pico_net_tcp_connection* connection) {
  return (sc_net_handle)connection;
}

static void forget(sc_pico_net_tcp_connection* connection) {
  if(connection->received_unread != NULL)
    pbuf_free(connection->received_unread);
  memset(connection, 0, sizeof *connection);
}

static void detach_from_lwip(struct tcp_pcb* pcb) {
  tcp_arg(pcb, NULL);
  tcp_recv(pcb, NULL);
  tcp_sent(pcb, NULL);
  tcp_err(pcb, NULL);
}

static err_t on_receive(void* arg, struct tcp_pcb* pcb, struct pbuf* p,
                        err_t err) {
  sc_pico_net_tcp_connection* connection = arg;
  (void)pcb;
  (void)err;
  if(p == NULL) {
    connection->is_peer_closed = true;
    return ERR_OK;
  }
  if(connection->received_unread == NULL) {
    connection->received_unread = p;
  } else {
    pbuf_cat(connection->received_unread, p);
  }
  return ERR_OK;
}

static err_t on_sent(void* arg, struct tcp_pcb* pcb, u16_t length) {
  sc_pico_net_tcp_connection* connection = arg;
  (void)pcb;
  (void)length;
  connection->last_ack_ms = now_ms();
  return ERR_OK;
}

static void on_error(void* arg, err_t err) {
  sc_pico_net_tcp_connection* connection = arg;
  (void)err;
  connection->pcb = NULL;
  if(connection->is_taken == false) {
    forget(connection);
    return;
  }
  connection->is_broken = true;
}

static sc_pico_net_tcp_connection* find_unused_or_null(sc_pico_net_tcp* tcp) {
  for(uint32_t index = 0; index < tcp->connection_count; index++) {
    if(tcp->connections[index].is_used == false)
      return &tcp->connections[index];
  }
  return NULL;
}

static err_t on_accept(void* arg, struct tcp_pcb* pcb, err_t err) {
  sc_pico_net_tcp* tcp = arg;
  if(err != ERR_OK || pcb == NULL) return ERR_VAL;
  sc_pico_net_tcp_connection* connection = find_unused_or_null(tcp);
  if(connection == NULL) {
    tcp_abort(pcb);
    return ERR_ABRT;
  }
  memset(connection, 0, sizeof *connection);
  connection->pcb = pcb;
  connection->is_used = true;
  connection->accepted_order = tcp->accepted_so_far++;
  connection->last_ack_ms = now_ms();
  tcp_nagle_disable(pcb);
  tcp_arg(pcb, connection);
  tcp_recv(pcb, on_receive);
  tcp_sent(pcb, on_sent);
  tcp_err(pcb, on_error);
  return ERR_OK;
}

static bool take_accepted_or_false(void* context, sc_net_handle* handle_out) {
  sc_pico_net_tcp* tcp = context;
  sc_pico_net_tcp_connection* oldest = NULL;
  for(uint32_t index = 0; index < tcp->connection_count; index++) {
    sc_pico_net_tcp_connection* connection = &tcp->connections[index];
    if(connection->is_used == false || connection->is_taken) continue;
    if(oldest == NULL || connection->accepted_order < oldest->accepted_order)
      oldest = connection;
  }
  if(oldest == NULL) return false;
  oldest->is_taken = true;
  *handle_out = handle_of(oldest);
  return true;
}

static bool is_unacknowledged_for_too_long(
  const sc_pico_net_tcp_connection* connection) {
  return connection->unacknowledged_timeout_ms_or_zero != 0 &&
         connection->pcb != NULL &&
         connection->pcb->snd_queuelen != 0 &&
         now_ms() - connection->last_ack_ms >=
           connection->unacknowledged_timeout_ms_or_zero;
}

static int32_t nothing_to_read(const sc_pico_net_tcp_connection* connection) {
  if(connection->is_peer_closed) return 0;
  if(connection->is_broken || connection->pcb == NULL) return -1;
  return SC_NET_AGAIN;
}

static int32_t peek_first_byte(void* context, sc_net_handle handle,
                               uint8_t* byte_out) {
  (void)context;
  sc_pico_net_tcp_connection* connection = connection_of(handle);
  if(connection->is_broken) return -1;
  if(is_unacknowledged_for_too_long(connection)) return -1;
  if(connection->received_unread == NULL) return nothing_to_read(connection);
  *byte_out = pbuf_get_at(connection->received_unread, FIRST_BYTE_OFFSET);
  return ONE_BYTE_PEEKED;
}

static int32_t receive(void* context, sc_net_handle handle, uint8_t* bytes,
                       size_t n) {
  (void)context;
  sc_pico_net_tcp_connection* connection = connection_of(handle);
  if(is_unacknowledged_for_too_long(connection)) return -1;
  if(connection->received_unread == NULL) return nothing_to_read(connection);
  if(n > LWIP_U16_COUNT_MAX) n = LWIP_U16_COUNT_MAX;
  u16_t taken =
    pbuf_copy_partial(connection->received_unread, bytes, (u16_t)n, 0);
  connection->received_unread =
    pbuf_free_header(connection->received_unread, taken);
  if(connection->pcb != NULL) tcp_recved(connection->pcb, taken);
  return taken;
}

static int32_t send_bytes(void* context, sc_net_handle handle,
                          const uint8_t* bytes, size_t n) {
  (void)context;
  sc_pico_net_tcp_connection* connection = connection_of(handle);
  if(connection->pcb == NULL || connection->is_broken) return -1;
  if(is_unacknowledged_for_too_long(connection)) return -1;
  size_t room_within_sndbuf = tcp_sndbuf(connection->pcb);
  if(room_within_sndbuf > n) room_within_sndbuf = n;
  if(room_within_sndbuf == 0) return SC_NET_AGAIN;
  bool was_idle = connection->pcb->snd_queuelen == 0;
  err_t err = tcp_write(connection->pcb, bytes, (u16_t)room_within_sndbuf,
                        TCP_WRITE_FLAG_COPY);
  if(err == ERR_MEM) return SC_NET_AGAIN;
  if(err != ERR_OK) return -1;
  if(was_idle) connection->last_ack_ms = now_ms();
  return (int32_t)room_within_sndbuf;
}

static void set_unacknowledged_data_timeout(void* context, sc_net_handle handle,
                                            uint32_t ms) {
  (void)context;
  connection_of(handle)->unacknowledged_timeout_ms_or_zero = ms;
}

static uint32_t local_ipv4_network_order(void* context, sc_net_handle handle) {
  (void)context;
  const sc_pico_net_tcp_connection* connection = connection_of(handle);
  if(connection->pcb == NULL) return NO_LOCAL_IPV4;
  return ip4_addr_get_u32(ip_2_ip4(&connection->pcb->local_ip));
}

static void flush(void* context, sc_net_handle handle) {
  (void)context;
  sc_pico_net_tcp_connection* connection = connection_of(handle);
  if(connection->pcb != NULL) tcp_output(connection->pcb);
}

static bool is_the_peer_gone(const sc_pico_net_tcp_connection* connection) {
  return connection->pcb->snd_queuelen != 0 &&
         now_ms() - connection->last_ack_ms >=
           SC_PICO_NET_TCP_NO_ACK_MS_MEANS_THE_PEER_IS_GONE;
}

static void drop_the_unread_bytes_so_lwip_closes_without_a_reset(
  sc_pico_net_tcp_connection* connection) {
  if(connection->received_unread == NULL) return;
  tcp_recved(connection->pcb, connection->received_unread->tot_len);
  pbuf_free(connection->received_unread);
  connection->received_unread = NULL;
}

static void close_connection(void* context, sc_net_handle handle,
                             bool is_graceful) {
  (void)context;
  sc_pico_net_tcp_connection* connection = connection_of(handle);
  struct tcp_pcb* pcb = connection->pcb;
  if(pcb != NULL) {
    bool is_aborted = is_graceful == false || is_the_peer_gone(connection);
    detach_from_lwip(pcb);
    if(is_aborted == false)
      drop_the_unread_bytes_so_lwip_closes_without_a_reset(connection);
    if(is_aborted || tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
  }
  forget(connection);
}

int32_t sc_pico_net_tcp_listen(
  sc_pico_net_tcp* tcp, uint16_t port, uint8_t backlog,
  sc_pico_net_tcp_connection* connections_outliving_the_listener,
  uint32_t connection_count) {
  memset(tcp, 0, sizeof *tcp);
  memset(connections_outliving_the_listener, 0,
         connection_count * sizeof connections_outliving_the_listener[0]);
  tcp->connections = connections_outliving_the_listener;
  tcp->connection_count = connection_count;
  struct tcp_pcb* pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
  if(pcb == NULL) return -1;
  if(tcp_bind(pcb, IP_ANY_TYPE, port) != ERR_OK) {
    tcp_close(pcb);
    return -1;
  }
  tcp->listener = tcp_listen_with_backlog(pcb, backlog);
  if(tcp->listener == NULL) {
    tcp_close(pcb);
    return -1;
  }
  tcp_arg(tcp->listener, tcp);
  tcp_accept(tcp->listener, on_accept);
  return 0;
}

sc_net sc_pico_net_tcp_interface(sc_pico_net_tcp* tcp_outliving_the_interface) {
  sc_net interface = {
    .context = tcp_outliving_the_interface,
    .take_accepted_or_false = take_accepted_or_false,
    .peek_first_byte = peek_first_byte,
    .receive = receive,
    .send = send_bytes,
    .set_unacknowledged_data_timeout = set_unacknowledged_data_timeout,
    .local_ipv4_network_order = local_ipv4_network_order,
    .flush = flush,
    .close = close_connection,
  };
  return interface;
}
