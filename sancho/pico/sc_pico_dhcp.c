/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A minimal DHCP server (RFC 2131) for the setup AP: one /24, sixteen
 * addresses (192.168.4.16..31), the AP as router and DNS server, so a
 * phone that joins sends its captive probes to the portal. It answers
 * DISCOVER, REQUEST and RELEASE; everything else is ignored. */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lwip/ip.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/sys.h"
#include "lwip/udp.h"
#include "sc_pico_net.h"

#define SERVER_PORT 67
#define CLIENT_PORT 68

/* the fixed part of a message, then the "magic cookie", then options */
#define MESSAGE_OP 0
#define MESSAGE_HTYPE 1
#define MESSAGE_HLEN 2
#define MESSAGE_XID 4
#define MESSAGE_FLAGS 10
#define MESSAGE_CIADDR 12
#define MESSAGE_YIADDR 16
#define MESSAGE_GIADDR 24
#define MESSAGE_CHADDR 28
#define MESSAGE_COOKIE 236
#define MESSAGE_OPTIONS 240
/* the client hardware address field is 16 bytes; Ethernet uses 6 */
#define CHADDR_BYTES 16
#define MAC_BYTES 6
/* a reply is padded to BOOTP's minimum; requests up to this are read */
#define REPLY_BYTES 300
#define REQUEST_MAX 576

#define OP_REQUEST 1
#define OP_REPLY 2
#define HTYPE_ETHERNET 1

/* options (RFC 2132) */
#define OPTION_PAD 0
#define OPTION_SUBNET_MASK 1
#define OPTION_ROUTER 3
#define OPTION_DNS_SERVER 6
#define OPTION_REQUESTED_ADDRESS 50
#define OPTION_LEASE_TIME 51
#define OPTION_MESSAGE_TYPE 53
#define OPTION_SERVER_ID 54
#define OPTION_END 255

/* message types (option 53) */
#define TYPE_DISCOVER 1
#define TYPE_OFFER 2
#define TYPE_REQUEST 3
#define TYPE_DECLINE 4
#define TYPE_ACK 5
#define TYPE_NAK 6
#define TYPE_RELEASE 7

#define POOL_SIZE (SC_PICO_DHCP_LAST_HOST - SC_PICO_DHCP_FIRST_HOST + 1)
/* a lease lasts an hour (the AP is up for minutes); an offer holds its
 * address for half a minute until the REQUEST comes */
#define LEASE_SECONDS 3600
#define OFFER_HOLD_MS 30000

/* One address of the pool. */
typedef struct lease {
  /* the client's MAC; meaningless while is_used is false */
  uint8_t mac[MAC_BYTES];
  /* true while offered or leased */
  bool is_used;
  /* sys_now() when the offer or lease runs out */
  uint32_t expires_ms;
} lease;

static struct udp_pcb* server_socket = NULL;
static struct netif* ap_interface = NULL;
static lease pool[POOL_SIZE];
static uint8_t request[REQUEST_MAX];

static uint32_t read_be32(const uint8_t* bytes) {
  /* network order: the first byte is the most significant */
  return ((uint32_t)bytes[0] << 24) |
         ((uint32_t)bytes[1] << 16) |
         ((uint32_t)bytes[2] << 8) |
         (uint32_t)bytes[3];
}

static void write_be32(uint8_t* bytes, uint32_t value) {
  bytes[0] = (uint8_t)(value >> 24);
  bytes[1] = (uint8_t)(value >> 16);
  bytes[2] = (uint8_t)(value >> 8);
  bytes[3] = (uint8_t)value;
}

/* the AP's own address in host order (192.168.4.1) */
static uint32_t get_server_address(void) {
  return lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(ap_interface)));
}

/* 192.168.4.<host> in host order */
static uint32_t get_pool_address(uint32_t index) {
  uint32_t network = get_server_address() & 0xFFFFFF00u;
  return network | (SC_PICO_DHCP_FIRST_HOST + index);
}

/* the pool index for address, or -1 when it is not one of ours */
static int32_t find_index_of_address(uint32_t address) {
  if((address & 0xFFFFFF00u) != (get_server_address() & 0xFFFFFF00u)) return -1;
  uint32_t host = address & 0xFFu;
  if(host < SC_PICO_DHCP_FIRST_HOST || host > SC_PICO_DHCP_LAST_HOST) return -1;
  /* safe: host is between first and last here */
  return (int32_t)(host - SC_PICO_DHCP_FIRST_HOST);
}

static bool is_expired(const lease* entry, uint32_t now_ms) {
  if(entry->is_used == false) return true;
  /* unsigned difference read as signed: right across a clock wrap */
  return (int32_t)(now_ms - entry->expires_ms) >= 0;
}

static bool is_owner(const lease* entry, const uint8_t* mac) {
  return entry->is_used && memcmp(entry->mac, mac, MAC_BYTES) == 0;
}

/* the client's current offer or lease, else a free (or expired) slot,
 * else -1 (pool full) */
static int32_t find_index_for_client(const uint8_t* mac, uint32_t now_ms) {
  for(uint32_t i = 0; i < POOL_SIZE; i++) {
    if(is_owner(&pool[i], mac)) return (int32_t)i;
  }
  for(uint32_t i = 0; i < POOL_SIZE; i++) {
    if(is_expired(&pool[i], now_ms)) return (int32_t)i;
  }
  return -1;
}

/* Finds option code in the options area; returns its value and puts
 * the value's length in *length, or NULL when it is absent. */
static const uint8_t* find_option(const uint8_t* options,
                                  uint32_t options_length, uint8_t code,
                                  uint8_t* length) {
  uint32_t at = 0;
  while(at < options_length) {
    uint8_t found = options[at];
    if(found == OPTION_END) return NULL;
    if(found == OPTION_PAD) {
      at++;
      continue;
    }
    if(at + 1 >= options_length) return NULL;
    uint8_t found_length = options[at + 1];
    if(at + 2 + found_length > options_length) return NULL;
    if(found == code) {
      *length = found_length;
      return options + at + 2;
    }
    at += 2 + found_length;
  }
  return NULL;
}

/* Appends option code with a 4-byte value; returns the next free byte. */
static uint8_t* put_option_address(uint8_t* at, uint8_t code, uint32_t value) {
  at[0] = code;
  at[1] = 4;
  write_be32(at + 2, value);
  return at + 6;
}

/* Sends a reply of type (OFFER, ACK, NAK) to the client whose message
 * is in request. offered: the address to give (0 for a NAK). */
static void send_reply(uint8_t type, uint32_t offered) {
  struct pbuf* packet = pbuf_alloc(PBUF_TRANSPORT, REPLY_BYTES, PBUF_RAM);
  if(packet == NULL) return;
  uint8_t* reply = packet->payload;
  memset(reply, 0, REPLY_BYTES);
  reply[MESSAGE_OP] = OP_REPLY;
  reply[MESSAGE_HTYPE] = HTYPE_ETHERNET;
  reply[MESSAGE_HLEN] = MAC_BYTES;
  /* the client matches its reply by the transaction id and flags */
  memcpy(reply + MESSAGE_XID, request + MESSAGE_XID, 4);
  memcpy(reply + MESSAGE_FLAGS, request + MESSAGE_FLAGS, 2);
  memcpy(reply + MESSAGE_GIADDR, request + MESSAGE_GIADDR, 4);
  memcpy(reply + MESSAGE_CHADDR, request + MESSAGE_CHADDR, CHADDR_BYTES);
  write_be32(reply + MESSAGE_YIADDR, offered);
  /* the magic cookie: 99.130.83.99 */
  reply[MESSAGE_COOKIE + 0] = 99;
  reply[MESSAGE_COOKIE + 1] = 130;
  reply[MESSAGE_COOKIE + 2] = 83;
  reply[MESSAGE_COOKIE + 3] = 99;

  uint32_t server = get_server_address();
  uint8_t* at = reply + MESSAGE_OPTIONS;
  at[0] = OPTION_MESSAGE_TYPE;
  at[1] = 1;
  at[2] = type;
  at += 3;
  at = put_option_address(at, OPTION_SERVER_ID, server);
  if(type != TYPE_NAK) {
    at = put_option_address(at, OPTION_LEASE_TIME, LEASE_SECONDS);
    at = put_option_address(at, OPTION_SUBNET_MASK, 0xFFFFFF00u);
    /* the AP as router and DNS: the phone's probes come to us */
    at = put_option_address(at, OPTION_ROUTER, server);
    at = put_option_address(at, OPTION_DNS_SERVER, server);
  }
  *at = OPTION_END;

  /* A client without an address (ciaddr 0) can only hear a broadcast:
   * it has no address for an ARP answer yet. A renewing one gets the
   * reply sent to its address. */
  ip_addr_t destination;
  uint32_t client = read_be32(request + MESSAGE_CIADDR);
  if(client == 0 || type == TYPE_NAK) {
    ip_addr_set_ip4_u32(&destination, IPADDR_BROADCAST);
  } else {
    ip_addr_set_ip4_u32(&destination, lwip_htonl(client));
  }
  udp_sendto_if(server_socket, packet, &destination, CLIENT_PORT, ap_interface);
  pbuf_free(packet);
}

static void answer_discover(const uint8_t* mac, uint32_t now_ms) {
  int32_t index = find_index_for_client(mac, now_ms);
  /* pool full: stay quiet, the client asks again */
  if(index < 0) return;
  lease* entry = &pool[index];
  memcpy(entry->mac, mac, MAC_BYTES);
  entry->is_used = true;
  entry->expires_ms = now_ms + OFFER_HOLD_MS;
  /* safe: index is not negative here */
  send_reply(TYPE_OFFER, get_pool_address((uint32_t)index));
}

static void answer_request(const uint8_t* mac, const uint8_t* options,
                           uint32_t options_length, uint32_t now_ms) {
  uint8_t length = 0;
  const uint8_t* server_id =
    find_option(options, options_length, OPTION_SERVER_ID, &length);
  /* the client took another server's offer */
  if(server_id != NULL &&
     length == 4 &&
     read_be32(server_id) != get_server_address())
    return;
  uint32_t wanted = read_be32(request + MESSAGE_CIADDR);
  const uint8_t* requested =
    find_option(options, options_length, OPTION_REQUESTED_ADDRESS, &length);
  if(requested != NULL && length == 4) wanted = read_be32(requested);

  int32_t index = find_index_of_address(wanted);
  if(index < 0) {
    send_reply(TYPE_NAK, 0);
    return;
  }
  lease* entry = &pool[index];
  if(is_owner(entry, mac) == false && is_expired(entry, now_ms) == false) {
    send_reply(TYPE_NAK, 0);
    return;
  }
  memcpy(entry->mac, mac, MAC_BYTES);
  entry->is_used = true;
  entry->expires_ms = now_ms + LEASE_SECONDS * 1000u;
  send_reply(TYPE_ACK, wanted);
}

static void answer_release(const uint8_t* mac) {
  int32_t index = find_index_of_address(read_be32(request + MESSAGE_CIADDR));
  if(index < 0) return;
  if(is_owner(&pool[index], mac)) pool[index].is_used = false;
}

static void receive_message(void* arg, struct udp_pcb* socket, struct pbuf* p,
                            const ip_addr_t* address, u16_t port) {
  (void)arg;
  (void)socket;
  (void)address;
  (void)port;
  /* only the AP's clients (udp_bind_netif already filters; this keeps
   * it true if the binding ever changes) */
  if(ip_current_input_netif() != ap_interface) {
    pbuf_free(p);
    return;
  }
  uint32_t length = pbuf_copy_partial(p, request, sizeof request, 0);
  pbuf_free(p);
  if(length < MESSAGE_OPTIONS) return;
  if(request[MESSAGE_OP] != OP_REQUEST) return;
  if(request[MESSAGE_HTYPE] != HTYPE_ETHERNET) return;
  if(request[MESSAGE_HLEN] != MAC_BYTES) return;
  if(request[MESSAGE_COOKIE] != 99 ||
     request[MESSAGE_COOKIE + 1] != 130 ||
     request[MESSAGE_COOKIE + 2] != 83 ||
     request[MESSAGE_COOKIE + 3] != 99)
    return;

  const uint8_t* options = request + MESSAGE_OPTIONS;
  uint32_t options_length = length - MESSAGE_OPTIONS;
  uint8_t type_length = 0;
  const uint8_t* type =
    find_option(options, options_length, OPTION_MESSAGE_TYPE, &type_length);
  if(type == NULL || type_length != 1) return;

  const uint8_t* mac = request + MESSAGE_CHADDR;
  uint32_t now_ms = sys_now();
  switch(type[0]) {
    case TYPE_DISCOVER:
      answer_discover(mac, now_ms);
      break;
    case TYPE_REQUEST:
      answer_request(mac, options, options_length, now_ms);
      break;
    case TYPE_RELEASE:
    case TYPE_DECLINE:
      answer_release(mac);
      break;
    default:
      break;
  }
}

int32_t sc_pico_dhcp_start(struct netif* ap) {
  if(server_socket != NULL) return 0;
  struct udp_pcb* socket = udp_new_ip_type(IPADDR_TYPE_V4);
  if(socket == NULL) return -1;
  ip_set_option(socket, SOF_BROADCAST);
  if(udp_bind(socket, IP4_ADDR_ANY, SERVER_PORT) != ERR_OK) {
    udp_remove(socket);
    return -1;
  }
  udp_bind_netif(socket, ap);
  memset(pool, 0, sizeof pool);
  ap_interface = ap;
  server_socket = socket;
  udp_recv(socket, receive_message, NULL);
  return 0;
}

void sc_pico_dhcp_stop(void) {
  if(server_socket == NULL) return;
  udp_remove(server_socket);
  server_socket = NULL;
  ap_interface = NULL;
}
