/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PORTAL_H
#define SC_PORTAL_H

#include <stdint.h>

#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_setup.h"

#define SC_PORTAL_IDLE_CLOSE_MS 10000
#define SC_PORTAL_EXCHANGE_MAX_MS 10000
#define SC_PORTAL_SILENT_CONNECTION_YIELDS_AFTER_MS 0
#define SC_PORTAL_BODY_TOO_LONG_CODE 413
#define SC_PORTAL_BODY_TOO_LONG_MESSAGE SC_SETUP_BODY_TOO_LONG_MESSAGE
#define SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES 512
#define SC_PORTAL_CONNECTION_OUT_BYTES_MIN \
  (SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES + SC_API_HEAD_AND_CHUNK_FRAME_MAX)

typedef struct sc_portal_config {
  sc_setup* setup_or_null;
  uint32_t ap_ipv4_network_order_or_zero;
} sc_portal_config;

void sc_portal_set(const sc_portal_config* config);

const sc_conn_config* sc_portal_conn_config(void);

void sc_portal_reply_from_setup(sc_api_reply* reply,
                                const sc_setup_reply* setup_reply);

#endif
