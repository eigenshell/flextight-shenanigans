/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _DEFAULT_SOURCE
#include "addresses.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "sc_tls.h"

#define LOOPBACK_NETWORK_FIRST_OCTET 127
#define HOST_NAME_BYTES 256
#define MDNS_SUFFIX ".local"

static const uint8_t LOOPBACK_ADDRESS[4] = {127, 0, 0, 1};

static bool is_dns_name_listed(const sc_tls_names* names, const char* name) {
  for(size_t index = 0; index < names->dns_count; index++) {
    if(strcmp(names->dns[index], name) == 0) return true;
  }
  return false;
}

static bool is_ipv4_listed(const sc_tls_names* names, uint32_t address) {
  for(size_t index = 0; index < names->ipv4_count; index++) {
    if(names->ipv4_network_order[index] == address) return true;
  }
  return false;
}

void addresses_add_dns_name(sc_tls_names* names, const char* name) {
  size_t length = strlen(name);
  if(length == 0 ||
     length >= SC_TLS_DNS_NAME_BYTES ||
     names->dns_count == SC_TLS_DNS_NAMES_MAX ||
     is_dns_name_listed(names, name))
    return;
  memcpy(names->dns[names->dns_count++], name, length + 1);
}

void addresses_add_ipv4(sc_tls_names* names, uint32_t address_network_order) {
  if(names->ipv4_count == SC_TLS_IPV4_MAX ||
     is_ipv4_listed(names, address_network_order))
    return;
  names->ipv4_network_order[names->ipv4_count++] = address_network_order;
}

static bool is_loopback(uint32_t address_network_order) {
  return (ntohl(address_network_order) >> 24) == LOOPBACK_NETWORK_FIRST_OCTET;
}

static void add_up_non_loopback_ipv4_addresses(sc_tls_names* names) {
  struct ifaddrs* all;
  if(getifaddrs(&all) != 0) return;
  for(const struct ifaddrs* each = all; each != NULL; each = each->ifa_next) {
    if(each->ifa_addr == NULL ||
       each->ifa_addr->sa_family != AF_INET ||
       (each->ifa_flags & IFF_UP) == 0 ||
       (each->ifa_flags & IFF_LOOPBACK) != 0)
      continue;
    const struct sockaddr_in* internet = (const void*)each->ifa_addr;
    uint32_t address = internet->sin_addr.s_addr;
    if(is_loopback(address) == false) addresses_add_ipv4(names, address);
  }
  freeifaddrs(all);
}

static bool ends_with_the_mdns_suffix(const char* name) {
  size_t length = strlen(name);
  size_t suffix = sizeof MDNS_SUFFIX - 1;
  return length >= suffix && strcmp(name + length - suffix, MDNS_SUFFIX) == 0;
}

static void add_the_host_name_and_its_mdns_name(sc_tls_names* names) {
  char host[HOST_NAME_BYTES];
  if(gethostname(host, sizeof host) != 0) return;
  host[sizeof host - 1] = '\0';
  addresses_add_dns_name(names, host);
  if(ends_with_the_mdns_suffix(host)) return;
  size_t length = strlen(host);
  if(length + sizeof MDNS_SUFFIX > SC_TLS_DNS_NAME_BYTES) return;
  char mdns[SC_TLS_DNS_NAME_BYTES];
  memcpy(mdns, host, length);
  memcpy(mdns + length, MDNS_SUFFIX, sizeof MDNS_SUFFIX);
  addresses_add_dns_name(names, mdns);
}

void addresses_name_this_machine(sc_tls_names* names) {
  uint32_t loopback;
  memset(names, 0, sizeof *names);
  memcpy(&loopback, LOOPBACK_ADDRESS, sizeof loopback);
  addresses_add_dns_name(names, "localhost");
  add_the_host_name_and_its_mdns_name(names);
  addresses_add_ipv4(names, loopback);
  add_up_non_loopback_ipv4_addresses(names);
}
