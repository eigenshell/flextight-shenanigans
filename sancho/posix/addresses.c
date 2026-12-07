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

#include "sc_machine_names.h"

#define LOOPBACK_NETWORK_FIRST_OCTET 127
#define HOST_NAME_BYTES 256

static const uint8_t LOOPBACK_ADDRESS[4] = {127, 0, 0, 1};

static bool is_loopback(uint32_t address_network_order) {
  return (ntohl(address_network_order) >> 24) == LOOPBACK_NETWORK_FIRST_OCTET;
}

static void add_up_non_loopback_ipv4_addresses(
  sc_machine_addresses* addresses) {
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
    if(is_loopback(address) == false)
      sc_machine_addresses_add_ipv4(addresses, address);
  }
  freeifaddrs(all);
}

static void add_the_host_name(sc_machine_addresses* addresses) {
  char host[HOST_NAME_BYTES];
  if(gethostname(host, sizeof host) != 0) return;
  host[sizeof host - 1] = '\0';
  sc_machine_addresses_set_host_name(addresses, host);
}

void addresses_of_this_machine(sc_machine_addresses* addresses) {
  uint32_t loopback;
  memset(addresses, 0, sizeof *addresses);
  memcpy(&loopback, LOOPBACK_ADDRESS, sizeof loopback);
  sc_machine_addresses_add_ipv4(addresses, loopback);
  add_the_host_name(addresses);
  add_up_non_loopback_ipv4_addresses(addresses);
}
