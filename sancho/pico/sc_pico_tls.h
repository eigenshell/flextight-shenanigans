/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_TLS_H
#define SC_PICO_TLS_H

#include <stdbool.h>
#include <stdint.h>

#include "mbedtls/ssl.h"

int32_t sc_pico_tls_init(void);

bool sc_pico_tls_recertify_for_station(uint32_t station_ipv4_network_order);

const mbedtls_ssl_config* sc_pico_tls_config_or_null(void);

#endif
