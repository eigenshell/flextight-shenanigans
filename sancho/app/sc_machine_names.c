/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_machine_names.h"

#include <stdbool.h>
#include <string.h>

#include "sc_tls.h"

#define LOOPBACK_NETWORK_FIRST_OCTET 127

static bool is_loopback(uint32_t address_network_order) {
  const uint8_t* octets = (const uint8_t*)&address_network_order;
  return octets[0] == LOOPBACK_NETWORK_FIRST_OCTET;
}

static bool is_dns_name_listed(const sc_tls_names* names, const char* name) {
  for(size_t index = 0; index < names->dns_count; index++) {
    if(strcmp(names->dns[index], name) == 0) return true;
  }
  return false;
}

static void add_dns_name(sc_tls_names* names, const char* name) {
  size_t length = strlen(name);
  if(length == 0 ||
     length >= SC_TLS_DNS_NAME_BYTES ||
     names->dns_count == SC_TLS_DNS_NAMES_MAX ||
     is_dns_name_listed(names, name))
    return;
  memcpy(names->dns[names->dns_count++], name, length + 1);
}

static bool ends_with_the_mdns_suffix(const char* name) {
  size_t length = strlen(name);
  size_t suffix = sizeof SC_MACHINE_NAMES_MDNS_SUFFIX - 1;
  return length >= suffix &&
         strcmp(name + length - suffix, SC_MACHINE_NAMES_MDNS_SUFFIX) == 0;
}

static void add_the_host_name_and_its_mdns_name(sc_tls_names* names,
                                                const char* host) {
  add_dns_name(names, host);
  if(ends_with_the_mdns_suffix(host)) return;
  size_t length = strlen(host);
  if(length + sizeof SC_MACHINE_NAMES_MDNS_SUFFIX > SC_TLS_DNS_NAME_BYTES)
    return;
  char mdns[SC_TLS_DNS_NAME_BYTES];
  memcpy(mdns, host, length);
  memcpy(mdns + length, SC_MACHINE_NAMES_MDNS_SUFFIX,
         sizeof SC_MACHINE_NAMES_MDNS_SUFFIX);
  add_dns_name(names, mdns);
}

static bool has_a_loopback_address(const sc_machine_addresses* addresses) {
  for(size_t index = 0; index < addresses->ipv4_count; index++) {
    if(is_loopback(addresses->ipv4_network_order[index])) return true;
  }
  return false;
}

void sc_machine_addresses_set_host_name(sc_machine_addresses* addresses,
                                        const char* host_name) {
  size_t length = strlen(host_name);
  if(length >= sizeof addresses->host_name_or_empty) return;
  memcpy(addresses->host_name_or_empty, host_name, length + 1);
}

void sc_machine_addresses_add_ipv4(sc_machine_addresses* addresses,
                                   uint32_t address_network_order) {
  if(addresses->ipv4_count == SC_TLS_IPV4_MAX) return;
  for(size_t index = 0; index < addresses->ipv4_count; index++) {
    if(addresses->ipv4_network_order[index] == address_network_order) return;
  }
  addresses->ipv4_network_order[addresses->ipv4_count++] =
    address_network_order;
}

void sc_machine_names_of(const sc_machine_addresses* addresses,
                         sc_tls_names* names) {
  memset(names, 0, sizeof *names);
  if(has_a_loopback_address(addresses))
    add_dns_name(names, SC_MACHINE_NAMES_LOOPBACK_NAME);
  if(addresses->host_name_or_empty[0] != '\0')
    add_the_host_name_and_its_mdns_name(names, addresses->host_name_or_empty);
  for(size_t index = 0; index < addresses->ipv4_count; index++) {
    names->ipv4_network_order[names->ipv4_count++] =
      addresses->ipv4_network_order[index];
  }
}
