/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_MACHINE_NAMES_H
#define SC_MACHINE_NAMES_H

#include <stddef.h>
#include <stdint.h>

#include "sc_tls.h"

#define SC_MACHINE_NAMES_MDNS_SUFFIX ".local"
#define SC_MACHINE_NAMES_LOOPBACK_NAME "localhost"

typedef struct sc_machine_addresses {
  char host_name_or_empty[SC_TLS_DNS_NAME_BYTES];
  uint32_t ipv4_network_order[SC_TLS_IPV4_MAX];
  size_t ipv4_count;
} sc_machine_addresses;

void sc_machine_addresses_set_host_name(sc_machine_addresses* addresses,
                                        const char* host_name);

void sc_machine_addresses_add_ipv4(sc_machine_addresses* addresses,
                                   uint32_t address_network_order);

void sc_machine_names_of(const sc_machine_addresses* addresses,
                         sc_tls_names* names);

#endif
