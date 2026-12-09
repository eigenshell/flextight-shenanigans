/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include "addresses_windows.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sc_machine_names.h"

#define LOOPBACK_NETWORK_FIRST_OCTET 127
#define HOST_NAME_BYTES 256
#define ADAPTER_LIST_FIRST_TRY_BYTES 16384
#define ADAPTER_LIST_TRIES 3
#define ADAPTER_FLAGS         \
  (GAA_FLAG_SKIP_ANYCAST |    \
   GAA_FLAG_SKIP_MULTICAST |  \
   GAA_FLAG_SKIP_DNS_SERVER | \
   GAA_FLAG_SKIP_FRIENDLY_NAME)

static const uint8_t LOOPBACK_ADDRESS[4] = {127, 0, 0, 1};

static bool is_loopback(uint32_t address_network_order) {
  return (ntohl(address_network_order) >> 24) == LOOPBACK_NETWORK_FIRST_OCTET;
}

static IP_ADAPTER_ADDRESSES* list_adapters_or_null(void) {
  ULONG bytes = ADAPTER_LIST_FIRST_TRY_BYTES;
  for(uint32_t attempt = 0; attempt < ADAPTER_LIST_TRIES; attempt++) {
    IP_ADAPTER_ADDRESSES* adapters = malloc(bytes);
    if(adapters == NULL) return NULL;
    ULONG answer =
      GetAdaptersAddresses(AF_INET, ADAPTER_FLAGS, NULL, adapters, &bytes);
    if(answer == NO_ERROR) return adapters;
    free(adapters);
    if(answer != ERROR_BUFFER_OVERFLOW) return NULL;
  }
  return NULL;
}

static bool is_up_and_not_loopback(const IP_ADAPTER_ADDRESSES* adapter) {
  return adapter->OperStatus == IfOperStatusUp &&
         adapter->IfType != IF_TYPE_SOFTWARE_LOOPBACK;
}

static void add_up_non_loopback_ipv4_addresses(
  sc_machine_addresses* addresses) {
  IP_ADAPTER_ADDRESSES* adapters = list_adapters_or_null();
  if(adapters == NULL) return;
  for(const IP_ADAPTER_ADDRESSES* adapter = adapters; adapter != NULL;
      adapter = adapter->Next) {
    if(is_up_and_not_loopback(adapter) == false) continue;
    for(const IP_ADAPTER_UNICAST_ADDRESS* unicast =
          adapter->FirstUnicastAddress;
        unicast != NULL; unicast = unicast->Next) {
      const struct sockaddr* address = unicast->Address.lpSockaddr;
      if(address == NULL || address->sa_family != AF_INET) continue;
      const struct sockaddr_in* internet = (const void*)address;
      uint32_t ipv4 = internet->sin_addr.s_addr;
      if(is_loopback(ipv4) == false)
        sc_machine_addresses_add_ipv4(addresses, ipv4);
    }
  }
  free(adapters);
}

static void add_the_host_name(sc_machine_addresses* addresses) {
  char host[HOST_NAME_BYTES];
  if(gethostname(host, sizeof host) != 0) return;
  host[sizeof host - 1] = '\0';
  sc_machine_addresses_set_host_name(addresses, host);
}

void addresses_windows_of_this_machine(sc_machine_addresses* addresses) {
  uint32_t loopback;
  memset(addresses, 0, sizeof *addresses);
  memcpy(&loopback, LOOPBACK_ADDRESS, sizeof loopback);
  sc_machine_addresses_add_ipv4(addresses, loopback);
  add_the_host_name(addresses);
  add_up_non_loopback_ipv4_addresses(addresses);
}
