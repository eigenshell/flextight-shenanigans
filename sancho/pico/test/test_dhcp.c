/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "pico/time.h"
#include "sc_pico_net.h"
#include "test/ftest.h"

#define IP_HEADER_BYTES 20
#define UDP_HEADER_BYTES 8
#define BOOTP_OP 0
#define BOOTP_HTYPE 1
#define BOOTP_HLEN 2
#define BOOTP_YIADDR 16
#define BOOTP_CHADDR 28
#define BOOTP_COOKIE 236
#define BOOTP_OPTIONS 240
#define BOOTP_BYTES 300
#define PACKET_BYTES (IP_HEADER_BYTES + UDP_HEADER_BYTES + BOOTP_BYTES)
#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define OPTION_PAD 0
#define OPTION_SUBNET_MASK 1
#define OPTION_ROUTER 3
#define OPTION_DNS_SERVER 6
#define OPTION_REQUESTED_ADDRESS 50
#define OPTION_MESSAGE_TYPE 53
#define OPTION_SERVER_ID 54
#define OPTION_END 255
#define TYPE_DISCOVER 1
#define TYPE_OFFER 2
#define TYPE_REQUEST 3
#define TYPE_ACK 5
#define ADDRESS_BYTES 4
#define OP_REPLY 2
#define IP_PROTOCOL_UDP 17
#define STATION_NETWORK_BYTE 1
#define AP_NETWORK_BYTE 4
#define USB_NETWORK_BYTE 7

typedef struct sent_packets {
  uint32_t count;
  uint8_t last[PACKET_BYTES];
} sent_packets;

static struct netif ap;
static struct netif station;
static struct netif usb;
static sent_packets sent_on_ap;
static sent_packets sent_on_station;
static sent_packets sent_on_usb;
static sc_pico_dhcp_server ap_server;
static sc_pico_dhcp_server usb_server;

#define START_MS 1000u
#define AN_HOUR_MS 3600000u
#define HALF_THE_32_BIT_CLOCK_MS 0x80000000u
#define A_MAC_NOT_IN_THE_POOL 0xEE

static uint64_t g_now_ms = START_MS;

u32_t sys_now(void) { return (u32_t)g_now_ms; }

absolute_time_t get_absolute_time(void) { return g_now_ms * 1000u; }

uint64_t to_us_since_boot(absolute_time_t t) { return t; }

static sent_packets* get_sent_on(const struct netif* netif) {
  if(netif == &ap) return &sent_on_ap;
  if(netif == &usb) return &sent_on_usb;
  return &sent_on_station;
}

static void forget_sent_packets(void) {
  memset(&sent_on_ap, 0, sizeof sent_on_ap);
  memset(&sent_on_station, 0, sizeof sent_on_station);
  memset(&sent_on_usb, 0, sizeof sent_on_usb);
}

static const uint8_t* get_bootp(const sent_packets* sent) {
  return sent->last + IP_HEADER_BYTES + UDP_HEADER_BYTES;
}

static const uint8_t* find_option_or_null(const uint8_t* bootp, uint8_t code) {
  uint32_t at = BOOTP_OPTIONS;
  while(at + 1 < BOOTP_BYTES && bootp[at] != OPTION_END) {
    if(bootp[at] == OPTION_PAD) {
      at++;
      continue;
    }
    if(bootp[at] == code) return bootp + at;
    at += 2 + bootp[at + 1];
  }
  return NULL;
}

static bool is_option_address(const uint8_t* option_or_null, uint8_t first,
                              uint8_t second, uint8_t third, uint8_t fourth) {
  if(option_or_null == NULL || option_or_null[1] != 4) return false;
  const uint8_t* value = option_or_null + 2;
  return value[0] == first &&
         value[1] == second &&
         value[2] == third &&
         value[3] == fourth;
}

static bool is_offer_in_pool_of(const uint8_t* bootp, uint8_t network_byte) {
  return bootp[BOOTP_OP] == OP_REPLY &&
         bootp[BOOTP_OPTIONS] == OPTION_MESSAGE_TYPE &&
         bootp[BOOTP_OPTIONS + 2] == TYPE_OFFER &&
         bootp[BOOTP_YIADDR + 0] == 192 &&
         bootp[BOOTP_YIADDR + 1] == 168 &&
         bootp[BOOTP_YIADDR + 2] == network_byte &&
         bootp[BOOTP_YIADDR + 3] >= SC_PICO_DHCP_FIRST_HOST &&
         bootp[BOOTP_YIADDR + 3] <= SC_PICO_DHCP_LAST_HOST;
}

static err_t keep_sent_packet(struct netif* netif, struct pbuf* packet,
                              const ip4_addr_t* destination) {
  (void)destination;
  sent_packets* sent = get_sent_on(netif);
  sent->count++;
  memset(sent->last, 0, sizeof sent->last);
  pbuf_copy_partial(packet, sent->last, sizeof sent->last, 0);
  return ERR_OK;
}

static err_t start_test_netif(struct netif* netif) {
  netif->output = keep_sent_packet;
  netif->mtu = 1500;
  netif->flags = NETIF_FLAG_BROADCAST;
  return ERR_OK;
}

static void add_netif(struct netif* netif, uint8_t network_byte) {
  ip4_addr_t address, mask, gateway;
  IP4_ADDR(&address, 192, 168, network_byte, 1);
  IP4_ADDR(&mask, 255, 255, 255, 0);
  IP4_ADDR(&gateway, 192, 168, network_byte, 1);
  netif_add(netif, &address, &mask, &gateway, NULL, start_test_netif,
            ip4_input);
  netif_set_up(netif);
}

static void put_big_endian16(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value >> 8);
  at[1] = (uint8_t)value;
}

static uint8_t g_client_mac_last_byte = 0x01;

static struct pbuf* make_client_message(const uint8_t* options,
                                        uint32_t options_length) {
  struct pbuf* packet = pbuf_alloc(PBUF_RAW, PACKET_BYTES, PBUF_RAM);
  CHECK(packet != NULL);
  uint8_t* bytes = packet->payload;
  memset(bytes, 0, PACKET_BYTES);
  bytes[0] = 0x45;
  put_big_endian16(bytes + 2, PACKET_BYTES);
  bytes[8] = 64;
  bytes[9] = IP_PROTOCOL_UDP;
  memset(bytes + 16, 0xff, 4);
  uint8_t* udp = bytes + IP_HEADER_BYTES;
  put_big_endian16(udp + 0, DHCP_CLIENT_PORT);
  put_big_endian16(udp + 2, DHCP_SERVER_PORT);
  put_big_endian16(udp + 4, UDP_HEADER_BYTES + BOOTP_BYTES);
  uint8_t* bootp = udp + UDP_HEADER_BYTES;
  bootp[BOOTP_OP] = 1;
  bootp[BOOTP_HTYPE] = 1;
  bootp[BOOTP_HLEN] = 6;
  const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, g_client_mac_last_byte};
  memcpy(bootp + BOOTP_CHADDR, mac, sizeof mac);
  static const uint8_t cookie[4] = {99, 130, 83, 99};
  memcpy(bootp + BOOTP_COOKIE, cookie, sizeof cookie);
  memcpy(bootp + BOOTP_OPTIONS, options, options_length);
  return packet;
}

static struct pbuf* make_discover(void) {
  static const uint8_t options[] = {OPTION_MESSAGE_TYPE, 1, TYPE_DISCOVER,
                                    OPTION_END};
  return make_client_message(options, sizeof options);
}

static struct pbuf* make_request(const uint8_t requested[ADDRESS_BYTES],
                                 const uint8_t server[ADDRESS_BYTES]) {
  uint8_t options[] = {OPTION_MESSAGE_TYPE, 1,
                       TYPE_REQUEST,        OPTION_REQUESTED_ADDRESS,
                       ADDRESS_BYTES,       requested[0],
                       requested[1],        requested[2],
                       requested[3],        OPTION_SERVER_ID,
                       ADDRESS_BYTES,       server[0],
                       server[1],           server[2],
                       server[3],           OPTION_END};
  return make_client_message(options, sizeof options);
}

static void test_ap_and_usb_servers_run_at_once(void) {
  const bool ap_offers_router_and_dns = true;
  const bool usb_offers_router_and_dns = false;
  CHECK(sc_pico_dhcp_start(&ap_server, &ap, ap_offers_router_and_dns) == 0);
  CHECK(sc_pico_dhcp_start(&usb_server, &usb, usb_offers_router_and_dns) == 0);

  forget_sent_packets();
  ip4_input(make_discover(), &ap);
  CHECK(sent_on_ap.count == 1);
  CHECK(sent_on_usb.count == 0);
  CHECK(sent_on_station.count == 0);
  const uint8_t* ap_offer = get_bootp(&sent_on_ap);
  CHECK(is_offer_in_pool_of(ap_offer, AP_NETWORK_BYTE));
  CHECK(is_option_address(find_option_or_null(ap_offer, OPTION_ROUTER), 192,
                          168, AP_NETWORK_BYTE, 1));
  CHECK(is_option_address(find_option_or_null(ap_offer, OPTION_DNS_SERVER), 192,
                          168, AP_NETWORK_BYTE, 1));

  forget_sent_packets();
  ip4_input(make_discover(), &usb);
  CHECK(sent_on_usb.count == 1);
  CHECK(sent_on_ap.count == 0);
  CHECK(sent_on_station.count == 0);
  CHECK(is_offer_in_pool_of(get_bootp(&sent_on_usb), USB_NETWORK_BYTE));
}

static void test_a_discover_from_the_station_side_is_dropped_by_the_bind(void) {
  forget_sent_packets();
  ip4_input(make_discover(), &station);
  CHECK(sent_on_ap.count == 0);
  CHECK(sent_on_station.count == 0);
  CHECK(sent_on_usb.count == 0);
}

static void test_a_discover_on_the_ap_gets_an_offer_on_the_ap(void) {
  forget_sent_packets();
  ip4_input(make_discover(), &ap);
  CHECK(sent_on_ap.count == 1);
  CHECK(sent_on_station.count == 0);
  CHECK(sent_on_usb.count == 0);
  CHECK(is_offer_in_pool_of(get_bootp(&sent_on_ap), AP_NETWORK_BYTE));
}

static void test_usb_offer_has_no_router_and_no_dns(void) {
  forget_sent_packets();
  ip4_input(make_discover(), &usb);
  CHECK(sent_on_usb.count == 1);
  const uint8_t* offer = get_bootp(&sent_on_usb);
  CHECK(is_offer_in_pool_of(offer, USB_NETWORK_BYTE));
  CHECK(find_option_or_null(offer, OPTION_ROUTER) == NULL);
  CHECK(find_option_or_null(offer, OPTION_DNS_SERVER) == NULL);
  CHECK(is_option_address(find_option_or_null(offer, OPTION_SUBNET_MASK), 255,
                          255, 255, 0));
}

static void test_usb_ack_has_no_router_and_no_dns(void) {
  forget_sent_packets();
  ip4_input(make_discover(), &usb);
  CHECK(sent_on_usb.count == 1);
  uint8_t offered[ADDRESS_BYTES];
  memcpy(offered, get_bootp(&sent_on_usb) + BOOTP_YIADDR, sizeof offered);
  const uint8_t usb_server[ADDRESS_BYTES] = {192, 168, USB_NETWORK_BYTE, 1};

  forget_sent_packets();
  ip4_input(make_request(offered, usb_server), &usb);
  CHECK(sent_on_usb.count == 1);
  CHECK(sent_on_ap.count == 0);
  CHECK(sent_on_station.count == 0);
  const uint8_t* ack = get_bootp(&sent_on_usb);
  CHECK(ack[BOOTP_OP] == OP_REPLY);
  const uint8_t* type = find_option_or_null(ack, OPTION_MESSAGE_TYPE);
  CHECK(type != NULL && type[2] == TYPE_ACK);
  CHECK(memcmp(ack + BOOTP_YIADDR, offered, sizeof offered) == 0);
  CHECK(find_option_or_null(ack, OPTION_ROUTER) == NULL);
  CHECK(find_option_or_null(ack, OPTION_DNS_SERVER) == NULL);
  CHECK(is_option_address(find_option_or_null(ack, OPTION_SUBNET_MASK), 255,
                          255, 255, 0));
}

static void fill_the_usb_pool_with_offers_at(uint64_t now_ms) {
  sc_pico_dhcp_stop(&usb_server);
  CHECK(sc_pico_dhcp_start(&usb_server, &usb, false) == 0);
  g_now_ms = now_ms;
  for(uint32_t client = 0; client < SC_PICO_DHCP_POOL_SIZE; client++) {
    g_client_mac_last_byte = (uint8_t)(0x10 + client);
    forget_sent_packets();
    ip4_input(make_discover(), &usb);
    CHECK(sent_on_usb.count == 1);
  }
  g_client_mac_last_byte = A_MAC_NOT_IN_THE_POOL;
  forget_sent_packets();
  ip4_input(make_discover(), &usb);
  CHECK(sent_on_usb.count == 0);
}

static void check_a_new_client_gets_an_offer(void) {
  g_client_mac_last_byte = A_MAC_NOT_IN_THE_POOL;
  forget_sent_packets();
  ip4_input(make_discover(), &usb);
  CHECK(sent_on_usb.count == 1);
  CHECK(is_offer_in_pool_of(get_bootp(&sent_on_usb), USB_NETWORK_BYTE));
}

static void test_offers_lapsed_weeks_ago_free_their_place(void) {
  fill_the_usb_pool_with_offers_at(START_MS);
  g_now_ms = START_MS + AN_HOUR_MS + HALF_THE_32_BIT_CLOCK_MS;
  check_a_new_client_gets_an_offer();
}

int main(void) {
  lwip_init();
  add_netif(&station, STATION_NETWORK_BYTE);
  add_netif(&ap, AP_NETWORK_BYTE);
  add_netif(&usb, USB_NETWORK_BYTE);
  test_ap_and_usb_servers_run_at_once();
  test_a_discover_from_the_station_side_is_dropped_by_the_bind();
  test_a_discover_on_the_ap_gets_an_offer_on_the_ap();
  test_usb_offer_has_no_router_and_no_dns();
  test_usb_ack_has_no_router_and_no_dns();
  test_offers_lapsed_weeks_ago_free_their_place();
  sc_pico_dhcp_stop(&usb_server);
  sc_pico_dhcp_stop(&ap_server);
  return TEST_DONE();
}
