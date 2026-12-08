/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PORTAL_H
#define SC_PORTAL_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_flash.h"
#include "sc_platform.h"
#include "sc_setup.h"

#define SC_PORTAL_IDLE_CLOSE_MS 10000
#define SC_PORTAL_EXCHANGE_MAX_MS 10000
#define SC_PORTAL_SILENT_CONNECTION_YIELDS_AFTER_MS 0
#define SC_PORTAL_BODY_TOO_LONG_CODE 413
#define SC_PORTAL_BODY_TOO_LONG_MESSAGE SC_SETUP_BODY_TOO_LONG_MESSAGE
#define SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES 512
#define SC_PORTAL_CONNECTION_OUT_BYTES_MIN \
  (SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES + SC_API_HEAD_AND_CHUNK_FRAME_MAX)
#define SC_PORTAL_POLL_PERIOD_MS 100
#define SC_PORTAL_SAVED_NETWORKS_RETRY_PAUSE_MS 10000
#define SC_PORTAL_SAVED_NETWORKS_RETRY_PAUSE_WITH_AP_OPEN_MS 60000
#define SC_PORTAL_RECOVERY_QUIET_MS (5u * 60u * 1000u)

typedef struct sc_portal_wifi {
  sc_setup_radio radio;
  void (*ap_open)(void* radio_ctx);
  const sc_flash* saved_networks;
  sc_setup_device device;
  const sc_platform* platform;
} sc_portal_wifi;

int32_t sc_portal_start(const sc_portal_wifi* wifi_outliving_sancho);

void sc_portal_stop(void);

void sc_portal_poll(uint32_t now_ms);

int32_t sc_portal_forget_the_networks(void);

const sc_conn_config* sc_portal_conn_config(void);

bool sc_portal_route(const sc_conn_request* request, sc_api_reply* reply);

void sc_portal_reply_from_setup(sc_api_reply* reply,
                                const sc_setup_reply* setup_reply);

#endif
