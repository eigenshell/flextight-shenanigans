/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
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
#define OPTION_MESSAGE_TYPE 53
#define OPTION_END 255
#define TYPE_DISCOVER 1
#define TYPE_OFFER 2
#define OP_REPLY 2
#define IP_PROTOCOL_UDP 17

typedef struct sent_packets {
  uint32_t count;
  uint8_t last[PACKET_BYTES];
} sent_packets;

static struct netif ap;
static struct netif station;
static sent_packets sent_on_ap;
static sent_packets sent_on_station;

u32_t sys_now(void) { return 1000; }

static err_t keep_sent_packet(struct netif* netif, struct pbuf* packet,
                              const ip4_addr_t* destination) {
  (void)destination;
  sent_packets* sent = netif == &ap ? &sent_on_ap : &sent_on_station;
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

static struct pbuf* make_discover(void) {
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
  static const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
  memcpy(bootp + BOOTP_CHADDR, mac, sizeof mac);
  static const uint8_t cookie[4] = {99, 130, 83, 99};
  memcpy(bootp + BOOTP_COOKIE, cookie, sizeof cookie);
  bootp[BOOTP_OPTIONS + 0] = OPTION_MESSAGE_TYPE;
  bootp[BOOTP_OPTIONS + 1] = 1;
  bootp[BOOTP_OPTIONS + 2] = TYPE_DISCOVER;
  bootp[BOOTP_OPTIONS + 3] = OPTION_END;
  return packet;
}

static void test_a_discover_from_the_station_side_is_dropped_by_the_bind(void) {
  memset(&sent_on_ap, 0, sizeof sent_on_ap);
  memset(&sent_on_station, 0, sizeof sent_on_station);
  ip4_input(make_discover(), &station);
  CHECK(sent_on_ap.count == 0);
  CHECK(sent_on_station.count == 0);
}

static void test_a_discover_on_the_ap_gets_an_offer_on_the_ap(void) {
  memset(&sent_on_ap, 0, sizeof sent_on_ap);
  memset(&sent_on_station, 0, sizeof sent_on_station);
  ip4_input(make_discover(), &ap);
  CHECK(sent_on_ap.count == 1);
  CHECK(sent_on_station.count == 0);
  const uint8_t* bootp = sent_on_ap.last + IP_HEADER_BYTES + UDP_HEADER_BYTES;
  CHECK(bootp[BOOTP_OP] == OP_REPLY);
  CHECK(bootp[BOOTP_OPTIONS] == OPTION_MESSAGE_TYPE);
  CHECK(bootp[BOOTP_OPTIONS + 2] == TYPE_OFFER);
  CHECK(bootp[BOOTP_YIADDR + 0] == 192);
  CHECK(bootp[BOOTP_YIADDR + 1] == 168);
  CHECK(bootp[BOOTP_YIADDR + 2] == 4);
  CHECK(bootp[BOOTP_YIADDR + 3] >= SC_PICO_DHCP_FIRST_HOST);
  CHECK(bootp[BOOTP_YIADDR + 3] <= SC_PICO_DHCP_LAST_HOST);
}

int main(void) {
  lwip_init();
  add_netif(&station, 1);
  add_netif(&ap, 4);
  CHECK(sc_pico_dhcp_start(&ap) == 0);
  test_a_discover_from_the_station_side_is_dropped_by_the_bind();
  test_a_discover_on_the_ap_gets_an_offer_on_the_ap();
  sc_pico_dhcp_stop();
  return TEST_DONE();
}
