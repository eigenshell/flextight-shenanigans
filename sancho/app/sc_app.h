/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_APP_H
#define SC_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_microcode.h"
#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_conn.h"
#include "sc_events.h"
#include "sc_flash.h"
#include "sc_machine_names.h"
#include "sc_outputs.h"
#include "sc_platform.h"
#include "sc_server.h"
#include "sc_tls.h"

#define SC_APP_STATUS_LOG_PERIOD_MS 60000
#define SC_APP_REQUEST_BODY_MAX_BYTES (16 * 1024)
#define SC_APP_MICROCODE_BODY_MAX_BYTES (64 * 1024)
#define SC_APP_KEPT_CONNECTION_IDLE_MS 30000
#define SC_APP_CONNECTION_OUT_BYTES_MIN SC_API_PULL_MIN
#define SC_APP_SILENT_CONNECTION_YIELDS_AFTER_MS 2000
#define SC_APP_NAMES_LOOK_PERIOD_MS 1000
#define SC_APP_NAMES_LOOK_PERIOD_AFTER_FAILED_REMAKES_MAX_MS 60000
#define SC_APP_MICROCODE_PATH "/setup/microcode"
#define SC_APP_NO_HOST_ERROR "no Host: use https://"
#define SC_APP_NOT_A_PATH_ERROR "the address is not a path"
#define SC_APP_TOO_LONG_TO_REDIRECT_ERROR "the address is too long to redirect"
#define SC_APP_UNANSWERED_REPLY_CODE 0

typedef sc_api_route_result sc_app_extra_route(void* context,
                                               const sc_conn_request* request,
                                               sc_api_reply* reply);

typedef struct sc_app_config {
  const sc_platform* platform;
  const sc_flash* microcode_data;
  const uint8_t* microcode_data_mapped_or_null;
  const ft_microcode_entry* known_microcode;
  uint32_t known_microcode_count;
  uint32_t run_id;
  const char* version;
  uint32_t controller_alive_ms;
  uint32_t data_socket_ping_ms;
  const char* redirect_fallback_host;
  sc_outputs_test_knobs outputs_test_knobs;
  sc_app_extra_route* extra_route_or_null;
  void* extra_route_context;
  void (*before_the_first_open_or_null)(void);
  void (*list_the_addresses)(sc_machine_addresses* addresses);
} sc_app_config;

int32_t sc_app_start(const sc_app_config* config_outliving_the_run);

const sc_conn_config* sc_app_conn_config(void);

uint32_t sc_app_poll(uint32_t now_ms);

int32_t sc_app_stop(void);

int32_t sc_app_redirect_location(char* out, size_t capacity,
                                 const char* host_or_empty, const char* target,
                                 bool is_port_kept, ft_err* error);

sc_events* sc_app_events(void);

void sc_app_renew_the_handshakes_of(sc_server* tls_server);

int32_t sc_app_import_microcode_if_none_stored(
  const char* source, const uint8_t* image_or_null, size_t length_bytes,
  const char* unread_reason_or_null);

bool sc_app_has_job(void);

sc_api_check sc_app_touch(const char* token_or_empty);

#endif
