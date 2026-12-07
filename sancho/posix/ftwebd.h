/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_H
#define FTWEBD_H
#include <stdbool.h>
#include <stdint.h>

#include "sc_app.h"
#include "sc_machine_names.h"
#include "sc_platform.h"

#define FTWEBD_CONNECTION_OUT_BYTES 16384

typedef struct ftwebd_variant {
  const char* default_state_dir;
  bool is_tls_by_default;
  bool (*takes_option_with_value_or_null)(const char* name, const char* value);
  int32_t (*start_or_null)(const sc_platform* platform);
  bool (*lists_the_addresses_instead_or_null)(sc_machine_addresses* addresses);
  void (*adds_to_the_app_config_or_null)(sc_app_config* config);
} ftwebd_variant;

int ftwebd_main(int argc, char** argv, const ftwebd_variant* variant);

#endif
