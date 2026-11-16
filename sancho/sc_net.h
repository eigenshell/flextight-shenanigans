/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_NET_H
#define SC_NET_H

/* The transport seam under sc_webdav: one connection at a time. ftwebd
 * fills it with POSIX sockets and mbedTLS (server/net.c), the RP2350
 * with lwIP, the tests with an in-process fake (test/fake_dav.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_queue.h"

typedef struct sc_net_ops {
  void* context;
  /* 0; -1 (reason filled) a failure a retry may mend; -2 (reason) a
   * refusal none does: plain http to a non-LAN address, no TLS roots,
   * a certificate that does not verify. tls: https; lan_only: refuse a
   * non-LAN address */
  int32_t (*connect)(void* context, const char* host, uint16_t port, bool tls,
                     bool lan_only, uint32_t timeout_ms,
                     char reason[SC_REASON_MAX]);
  /* all length bytes, 0; -1 on error or timeout */
  int32_t (*send)(void* context, const uint8_t* bytes, size_t length,
                  uint32_t timeout_ms);
  /* > 0 bytes got, 0 closed by the peer, -1 error or timeout */
  int32_t (*receive)(void* context, uint8_t* bytes, size_t capacity,
                     uint32_t timeout_ms);
  void (*close)(void* context);
  uint32_t (*now_ms)(void* context);
  void (*sleep_ms)(void* context, uint32_t ms);
} sc_net_ops;

#endif
