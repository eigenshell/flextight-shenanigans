/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_ADDRESSES_H
#define FTWEBD_ADDRESSES_H

#include "sc_tls.h"

void addresses_name_this_machine(sc_tls_names* names);

void addresses_add_dns_name(sc_tls_names* names, const char* name);

void addresses_add_ipv4(sc_tls_names* names, uint32_t address_network_order);

#endif
