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

int32_t sc_pico_dhcp_start(struct netif* ap);
int32_t sc_pico_dns_start(struct netif* ap);

void sc_pico_dhcp_stop(void);
void sc_pico_dns_stop(void);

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

/* What serves the requests of one kind of connection. Every function
 * gets context back and runs inside an lwIP callback: none may start a
 * SCSI command or write flash. */
typedef struct sc_pico_http_site {
  sc_pico_http_body (*place_body_or_null)(void* context,
                                          const sc_pico_http_request* request,
                                          uint8_t** site_buffer_out,
                                          sc_setup_reply* refusal_out);
  /* reply's body must stay put until the reply has gone out. Status 0
   * defers it to sc_pico_http_send_deferred_answer, from the main loop. */
  void (*answer_now_or_defer)(void* context,
                              const sc_pico_http_request* request,
                              const uint8_t* body_or_null,
                              sc_setup_reply* reply);
  void (*take_back_body_buffer_or_null)(void* context);
  void* context;
} sc_pico_http_site;

int32_t sc_pico_http_start_portal(struct netif* ap, sc_setup* setup);

void sc_pico_http_stop_portal(void);

int32_t sc_pico_http_serve_station(
  const sc_pico_http_site* site_outliving_server);

bool sc_pico_http_is_deferred_answer_awaited(uint32_t turn);

/* Nothing when that request is no longer waiting. From the main loop,
 * never from a site's function. reply's body must stay put until it has
 * gone out. */
void sc_pico_http_send_deferred_answer(uint32_t turn,
                                       const sc_setup_reply* reply);

#endif
