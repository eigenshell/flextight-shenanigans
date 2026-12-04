/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_CORE_H
#define FTWEBD_CORE_H

#include <stdint.h>

#include "sc_api.h"
#include "sc_conn.h"

typedef int32_t ftwebd_start_tls_function(const char* tls_dir);
typedef int32_t ftwebd_start_wake_function(void);
typedef void ftwebd_wake_function(void* unused_context);

typedef struct ftwebd_options {
  const char* microcode_or_null;
  const char* tls_dir;
  ftwebd_start_tls_function* start_tls_or_null;
  ftwebd_start_wake_function* start_wake_or_null;
  ftwebd_wake_function* wake;
  const char* www;
  const char* state_dir;
  uint32_t alive_ms;
  uint32_t ping_ms;
  const char* setup_flash_or_null;
  const char* update_dir_or_null;
} ftwebd_options;

int32_t ftwebd_make_directory(const char* path);

int32_t ftwebd_start_modules(const ftwebd_options* options);

int32_t ftwebd_start_queue(void);

int32_t ftwebd_stop(void);

sc_api* ftwebd_api(void);

sc_api_route_result ftwebd_route(const sc_conn_request* request_in,
                                 sc_api_reply* reply);

uint32_t ftwebd_tick(void);

#endif
