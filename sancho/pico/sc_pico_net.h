/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's small servers, on lwIP's raw API. On the setup AP (plan S3,
 * S5): DHCP (pool 192.168.4.16..31) and DNS (every A query answered
 * with 192.168.4.1, so captive probes land on the portal), each bound
 * to the AP's interface only (a DHCP server on the user's LAN would
 * hand out addresses there). HTTP/1.1 on port 80 of every interface,
 * one listener for two sites: a connection to the setup AP's address
 * gets the portal (sc_setup_handle), any other the station's site (the
 * microcode page, sc_pico_microcode.c), so the LAN never sees the
 * portal. All run inside cyw43_arch_poll(), on the firmware's main
 * loop. */
#ifndef SC_PICO_NET_H
#define SC_PICO_NET_H

#include <stdbool.h>
#include <stdint.h>

#include "lwip/netif.h"
#include "sc_setup.h"

/* the AP's addresses: itself, and the DHCP pool's first and last host */
#define SC_PICO_AP_HOST 1
#define SC_PICO_DHCP_FIRST_HOST 16
#define SC_PICO_DHCP_LAST_HOST 31

/* Start answering on ap (its address is 192.168.4.1/24). 0, or -1 (no
 * socket: lwIP is out of PCBs). Starting twice is harmless. */
int32_t sc_pico_dhcp_start(struct netif* ap);
int32_t sc_pico_dns_start(struct netif* ap);

/* Stop and free the socket. Stopping a stopped server is harmless. */
void sc_pico_dhcp_stop(void);
void sc_pico_dns_stop(void);

/* ---- HTTP ------------------------------------------------------------ */

/* One request, as a site sees it once its headers are in. */
typedef struct sc_pico_http_request {
  /* "GET", "POST", ... */
  const char* method;
  /* the Host header ("" for none) */
  const char* host;
  /* the request target */
  const char* path;
  /* the Content-Length header (0 for none) */
  uint32_t content_length;
  /* the request's turn number: sc_pico_http_answer names it */
  uint32_t turn;
} sc_pico_http_request;

/* Where a site wants a request's body. */
typedef enum sc_pico_http_body {
  /* the server's own buffer: at most SC_SETUP_BODY_MAX bytes, a longer
   * body is refused (400) */
  SC_PICO_HTTP_BODY_OWN,
  /* the site's buffer (place_body's *buffer, content_length bytes or
   * more), until the site answers or drop_body gives it back */
  SC_PICO_HTTP_BODY_SITE,
  /* nowhere: the body is read and dropped, then the site's refusal is
   * sent (so the client reads it instead of a reset) */
  SC_PICO_HTTP_BODY_REFUSED
} sc_pico_http_body;

/* What serves the requests of one kind of connection. Every function
 * gets context back and runs inside an lwIP callback: none may start a
 * SCSI command or write flash. */
typedef struct sc_pico_http_site {
  /* The headers are in: where the body goes (see sc_pico_http_body);
   * SITE: *buffer receives the site's buffer; REFUSED: refusal receives
   * the answer. NULL: every body goes to the server's own buffer. */
  sc_pico_http_body (*place_body)(void* context,
                                  const sc_pico_http_request* request,
                                  uint8_t** buffer, sc_setup_reply* refusal);
  /* The whole request is in (body: where it was placed; NULL for none):
   * fill reply. Its body must stay put until the reply has gone out
   * (the next request is not taken before). Status 0: the answer comes
   * later, through sc_pico_http_answer, from the main loop. */
  void (*answer)(void* context, const sc_pico_http_request* request,
                 const uint8_t* body, sc_setup_reply* reply);
  /* A body placed in the site's buffer will never reach answer (the
   * client went away first): the buffer is the site's again. NULL:
   * nothing to do. */
  void (*drop_body)(void* context);
  /* the site's own state, passed to every function */
  void* context;
} sc_pico_http_site;

/* Serves the setup portal on ap (its address is 192.168.4.1/24):
 * connections to that address go to sc_setup_handle. setup must outlive
 * the portal. Starts the listener when it is not running. 0, or -1 (no
 * socket: lwIP is out of PCBs). Starting twice is harmless. */
int32_t sc_pico_http_start(struct netif* ap, sc_setup* setup);

/* Stops the portal: its connections are reset. The listener stays while
 * the station's site is served. Stopping a stopped portal is
 * harmless. */
void sc_pico_http_stop(void);

/* Serves site on every address but the setup AP's (the station's, on
 * the home network). site must outlive the server. Starts the listener
 * when it is not running. 0, or -1 (no socket). */
int32_t sc_pico_http_serve_station(const sc_pico_http_site* site);

/* true while the request of that turn waits for its answer (the site's
 * answer gave status 0 and the client is still there) */
bool sc_pico_http_is_answer_awaited(uint32_t turn);

/* Sends the answer a site put off, for the request of that turn; does
 * nothing when that request is no longer waiting (the client went
 * away). From the main loop, never from a site's function. reply's body
 * must stay put until it has gone out. */
void sc_pico_http_answer(uint32_t turn, const sc_setup_reply* reply);

#endif
