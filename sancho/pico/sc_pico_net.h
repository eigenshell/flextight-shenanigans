/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_NET_H
#define SC_PICO_NET_H

#include <stdbool.h>
#include <stdint.h>

#include "lwip/netif.h"
#include "sc_setup.h"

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

#define SC_PICO_HTTP_STATUS_DEFERRED 0

typedef struct sc_pico_http_request {
  const char* method;
  const char* host_or_empty;
  const char* path;
  uint32_t content_length_or_0;
  uint32_t turn_for_deferred_answer;
} sc_pico_http_request;

typedef enum sc_pico_http_body {
  SC_PICO_HTTP_BODY_IN_SERVER_BUFFER,
  SC_PICO_HTTP_BODY_IN_SITE_BUFFER,
  SC_PICO_HTTP_BODY_DRAINED_THEN_REFUSED
} sc_pico_http_body;

typedef struct sc_pico_http_site_inside_lwip_callbacks {
  sc_pico_http_body (*place_body_or_null)(void* context,
                                          const sc_pico_http_request* request,
                                          uint8_t** site_buffer_out,
                                          sc_setup_reply* refusal_out);
  void (*answer_now_or_defer)(void* context,
                              const sc_pico_http_request* request,
                              const uint8_t* body_or_null,
                              sc_setup_reply* reply_with_body_kept_until_sent);
  void (*take_back_body_buffer_or_null)(void* context);
  void* context;
} sc_pico_http_site_inside_lwip_callbacks;

int32_t sc_pico_http_start_portal(struct netif* ap, sc_setup* setup);

void sc_pico_http_stop_portal(void);

int32_t sc_pico_http_serve_station(
  const sc_pico_http_site_inside_lwip_callbacks* site_outliving_server);

bool sc_pico_http_is_deferred_answer_awaited(uint32_t turn);

void sc_pico_http_send_deferred_answer_from_the_loop_if_awaited(
  uint32_t turn, const sc_setup_reply* reply_with_body_kept_until_sent);

#endif
