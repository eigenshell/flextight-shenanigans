/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "sc_machine_names.h"
#include "test/ftest.h"

static uint32_t network_order(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  const uint8_t octets[4] = {a, b, c, d};
  uint32_t address;
  memcpy(&address, octets, sizeof address);
  return address;
}

static sc_machine_addresses no_addresses(void) {
  sc_machine_addresses addresses;
  memset(&addresses, 0, sizeof addresses);
  return addresses;
}

static void test_a_loopback_address_brings_localhost_first(void) {
  sc_machine_addresses addresses = no_addresses();
  sc_machine_addresses_add_ipv4(&addresses, network_order(127, 0, 0, 1));
  sc_machine_addresses_set_host_name(&addresses, "box");
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  CHECK(names.dns_count == 3);
  CHECK(strcmp(names.dns[0], "localhost") == 0);
  CHECK(strcmp(names.dns[1], "box") == 0);
  CHECK(strcmp(names.dns[2], "box.local") == 0);
  CHECK(names.ipv4_count == 1);
  CHECK(names.ipv4_network_order[0] == network_order(127, 0, 0, 1));
}

static void test_an_mdns_host_name_is_named_once(void) {
  sc_machine_addresses addresses = no_addresses();
  sc_machine_addresses_set_host_name(&addresses, "scanner.local");
  sc_machine_addresses_add_ipv4(&addresses, network_order(192, 168, 4, 1));
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  CHECK(names.dns_count == 1);
  CHECK(strcmp(names.dns[0], "scanner.local") == 0);
  CHECK(names.ipv4_count == 1);
}

static void test_without_loopback_or_host_only_the_addresses_name_it(void) {
  sc_machine_addresses addresses = no_addresses();
  sc_machine_addresses_add_ipv4(&addresses, network_order(192, 0, 2, 10));
  sc_machine_addresses_add_ipv4(&addresses, network_order(192, 0, 2, 10));
  sc_machine_addresses_add_ipv4(&addresses, network_order(203, 0, 113, 5));
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  CHECK(names.dns_count == 0);
  CHECK(names.ipv4_count == 2);
  CHECK(names.ipv4_network_order[1] == network_order(203, 0, 113, 5));
}

static void test_a_host_name_too_long_for_a_certificate_is_left_out(void) {
  char host[SC_TLS_DNS_NAME_BYTES + 1];
  memset(host, 'h', sizeof host - 1);
  host[sizeof host - 1] = '\0';
  sc_machine_addresses addresses = no_addresses();
  sc_machine_addresses_set_host_name(&addresses, host);
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  CHECK(names.dns_count == 0);
}

static void test_a_host_name_with_no_room_for_its_mdns_name_stays_alone(void) {
  char host[SC_TLS_DNS_NAME_BYTES - 2];
  memset(host, 'h', sizeof host - 1);
  host[sizeof host - 1] = '\0';
  sc_machine_addresses addresses = no_addresses();
  sc_machine_addresses_set_host_name(&addresses, host);
  sc_tls_names names;
  sc_machine_names_of(&addresses, &names);
  CHECK(names.dns_count == 1);
  CHECK(strcmp(names.dns[0], host) == 0);
}

static void test_the_addresses_stop_at_what_a_certificate_holds(void) {
  sc_machine_addresses addresses = no_addresses();
  for(uint8_t last = 1; last <= SC_TLS_IPV4_MAX + 2; last++)
    sc_machine_addresses_add_ipv4(&addresses, network_order(10, 0, 0, last));
  CHECK(addresses.ipv4_count == SC_TLS_IPV4_MAX);
}

int main(void) {
  test_a_loopback_address_brings_localhost_first();
  test_an_mdns_host_name_is_named_once();
  test_without_loopback_or_host_only_the_addresses_name_it();
  test_a_host_name_too_long_for_a_certificate_is_left_out();
  test_a_host_name_with_no_room_for_its_mdns_name_stays_alone();
  test_the_addresses_stop_at_what_a_certificate_holds();
  return TEST_DONE();
}
