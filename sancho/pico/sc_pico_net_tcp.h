/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_NET_TCP_H
#define SC_PICO_NET_TCP_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_net.h"

#define SC_PICO_NET_TCP_NO_ACK_MS_MEANS_THE_PEER_IS_GONE 10000u

struct pbuf;
struct tcp_pcb;

typedef struct sc_pico_net_tcp_connection {
  struct tcp_pcb* pcb;
  struct pbuf* received_unread;
  uint32_t accepted_order;
  uint32_t last_ack_ms;
  uint32_t unacknowledged_timeout_ms_or_zero;
  bool is_used;
  bool is_taken;
  bool is_peer_closed;
  bool is_broken;
} sc_pico_net_tcp_connection;

typedef struct sc_pico_net_tcp {
  struct tcp_pcb* listener;
  sc_pico_net_tcp_connection* connections;
  uint32_t connection_count;
  uint32_t accepted_so_far;
} sc_pico_net_tcp;

int32_t sc_pico_net_tcp_listen(
  sc_pico_net_tcp* tcp, uint16_t port, uint8_t backlog,
  sc_pico_net_tcp_connection* connections_outliving_the_listener,
  uint32_t connection_count);

sc_net sc_pico_net_tcp_interface(sc_pico_net_tcp* tcp_outliving_the_interface);

#endif
