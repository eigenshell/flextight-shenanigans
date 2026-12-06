/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_NET_H
#define SC_PICO_NET_H

#include <stdbool.h>
#include <stdint.h>

#include "lwip/netif.h"

#define SC_PICO_AP_HOST 1
#define SC_PICO_DHCP_FIRST_HOST 16
#define SC_PICO_DHCP_LAST_HOST 31
#define SC_PICO_DHCP_POOL_SIZE \
  (SC_PICO_DHCP_LAST_HOST - SC_PICO_DHCP_FIRST_HOST + 1)
#define SC_PICO_DHCP_MAC_BYTES 6

struct udp_pcb;

typedef struct sc_pico_dhcp_lease {
  uint8_t mac[SC_PICO_DHCP_MAC_BYTES];
  bool is_offered_or_leased;
  uint32_t expires_ms;
} sc_pico_dhcp_lease;

typedef struct sc_pico_dhcp_server sc_pico_dhcp_server;

struct sc_pico_dhcp_server {
  struct udp_pcb* socket_or_null;
  struct netif* netif;
  bool offers_router_and_dns;
  sc_pico_dhcp_lease pool[SC_PICO_DHCP_POOL_SIZE];
};

int32_t sc_pico_dhcp_start(sc_pico_dhcp_server* server, struct netif* netif,
                           bool offers_router_and_dns);
int32_t sc_pico_dns_start(struct netif* ap);

void sc_pico_dhcp_stop(sc_pico_dhcp_server* server);
void sc_pico_dns_stop(void);

#endif
