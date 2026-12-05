/* SPDX-License-Identifier: GPL-2.0-or-later */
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
#define CHADDR_BYTES 16
#define MAC_BYTES SC_PICO_DHCP_MAC_BYTES
#define BOOTP_MIN_REPLY_BYTES 300
#define REQUEST_MAX_BYTES 576

#define OP_REQUEST 1
#define OP_REPLY 2
#define HTYPE_ETHERNET 1

#define OPTION_PAD 0
#define OPTION_SUBNET_MASK 1
#define OPTION_ROUTER 3
#define OPTION_DNS_SERVER 6
#define OPTION_REQUESTED_ADDRESS 50
#define OPTION_LEASE_TIME 51
#define OPTION_MESSAGE_TYPE 53
#define OPTION_SERVER_ID 54
#define OPTION_END 255

#define TYPE_DISCOVER 1
#define TYPE_OFFER 2
#define TYPE_REQUEST 3
#define TYPE_DECLINE 4
#define TYPE_ACK 5
#define TYPE_NAK 6
#define TYPE_RELEASE 7

#define POOL_SIZE SC_PICO_DHCP_POOL_SIZE
#define LEASE_SECONDS 3600
#define OFFER_HOLD_UNTIL_REQUEST_MS 30000

static const uint8_t MAGIC_COOKIE[4] = {99, 130, 83, 99};

static uint8_t request[REQUEST_MAX_BYTES];

static uint32_t read_be32(const uint8_t* bytes) {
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

static uint32_t get_server_address_host_order(
  const sc_pico_dhcp_server* server) {
  return lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(server->netif)));
}

static uint32_t get_pool_address_host_order(const sc_pico_dhcp_server* server,
                                            uint32_t index) {
  uint32_t network = get_server_address_host_order(server) & 0xFFFFFF00u;
  return network | (SC_PICO_DHCP_FIRST_HOST + index);
}

static int32_t find_index_of_address(const sc_pico_dhcp_server* server,
                                     uint32_t address) {
  if((address & 0xFFFFFF00u) !=
     (get_server_address_host_order(server) & 0xFFFFFF00u)) {
    return -1;
  }
  uint32_t host = address & 0xFFu;
  if(host < SC_PICO_DHCP_FIRST_HOST || host > SC_PICO_DHCP_LAST_HOST) return -1;
  return (int32_t)(host - SC_PICO_DHCP_FIRST_HOST);
}

static bool is_deadline_reached(uint32_t now_ms, uint32_t deadline_ms) {
  int32_t ms_past_deadline_across_wrap = (int32_t)(now_ms - deadline_ms);
  return ms_past_deadline_across_wrap >= 0;
}

static bool is_expired(const sc_pico_dhcp_lease* entry, uint32_t now_ms) {
  if(entry->is_offered_or_leased == false) return true;
  return is_deadline_reached(now_ms, entry->expires_ms);
}

static bool is_owner(const sc_pico_dhcp_lease* entry, const uint8_t* mac) {
  return entry->is_offered_or_leased && memcmp(entry->mac, mac, MAC_BYTES) == 0;
}

static int32_t find_index_for_client(const sc_pico_dhcp_server* server,
                                     const uint8_t* mac, uint32_t now_ms) {
  for(uint32_t i = 0; i < POOL_SIZE; i++) {
    if(is_owner(&server->pool[i], mac)) return (int32_t)i;
  }
  for(uint32_t i = 0; i < POOL_SIZE; i++) {
    if(is_expired(&server->pool[i], now_ms)) return (int32_t)i;
  }
  return -1;
}

static const uint8_t* find_option(const uint8_t* options,
                                  uint32_t options_length, uint8_t code,
                                  uint8_t* value_length) {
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
      *value_length = found_length;
      return options + at + 2;
    }
    at += 2 + found_length;
  }
  return NULL;
}

static uint8_t* put_option_address(uint8_t* at, uint8_t code, uint32_t value) {
  at[0] = code;
  at[1] = 4;
  write_be32(at + 2, value);
  return at + 6;
}

static void send_reply(const sc_pico_dhcp_server* server, uint8_t type,
                       uint32_t offered_address_or_zero) {
  struct pbuf* packet =
    pbuf_alloc(PBUF_TRANSPORT, BOOTP_MIN_REPLY_BYTES, PBUF_RAM);
  if(packet == NULL) return;
  uint8_t* reply = packet->payload;
  memset(reply, 0, BOOTP_MIN_REPLY_BYTES);
  reply[MESSAGE_OP] = OP_REPLY;
  reply[MESSAGE_HTYPE] = HTYPE_ETHERNET;
  reply[MESSAGE_HLEN] = MAC_BYTES;
  memcpy(reply + MESSAGE_XID, request + MESSAGE_XID, 4);
  memcpy(reply + MESSAGE_FLAGS, request + MESSAGE_FLAGS, 2);
  memcpy(reply + MESSAGE_GIADDR, request + MESSAGE_GIADDR, 4);
  memcpy(reply + MESSAGE_CHADDR, request + MESSAGE_CHADDR, CHADDR_BYTES);
  write_be32(reply + MESSAGE_YIADDR, offered_address_or_zero);
  reply[MESSAGE_COOKIE + 0] = MAGIC_COOKIE[0];
  reply[MESSAGE_COOKIE + 1] = MAGIC_COOKIE[1];
  reply[MESSAGE_COOKIE + 2] = MAGIC_COOKIE[2];
  reply[MESSAGE_COOKIE + 3] = MAGIC_COOKIE[3];

  uint32_t server_address = get_server_address_host_order(server);
  uint8_t* at = reply + MESSAGE_OPTIONS;
  at[0] = OPTION_MESSAGE_TYPE;
  at[1] = 1;
  at[2] = type;
  at += 3;
  at = put_option_address(at, OPTION_SERVER_ID, server_address);
  if(type != TYPE_NAK) {
    at = put_option_address(at, OPTION_LEASE_TIME, LEASE_SECONDS);
    at = put_option_address(at, OPTION_SUBNET_MASK, 0xFFFFFF00u);
  }
  if(type != TYPE_NAK && server->offers_router_and_dns) {
    at = put_option_address(at, OPTION_ROUTER, server_address);
    at = put_option_address(at, OPTION_DNS_SERVER, server_address);
  }
  *at = OPTION_END;

  ip_addr_t destination;
  uint32_t client = read_be32(request + MESSAGE_CIADDR);
  bool client_hears_only_broadcasts = client == 0 || type == TYPE_NAK;
  if(client_hears_only_broadcasts) {
    ip_addr_set_ip4_u32(&destination, IPADDR_BROADCAST);
  } else {
    ip_addr_set_ip4_u32(&destination, lwip_htonl(client));
  }
  udp_sendto_if(server->socket_or_null, packet, &destination, CLIENT_PORT,
                server->netif);
  pbuf_free(packet);
}

static void answer_discover(sc_pico_dhcp_server* server, const uint8_t* mac,
                            uint32_t now_ms) {
  int32_t index = find_index_for_client(server, mac, now_ms);
  if(index < 0) return;
  sc_pico_dhcp_lease* entry = &server->pool[index];
  memcpy(entry->mac, mac, MAC_BYTES);
  entry->is_offered_or_leased = true;
  entry->expires_ms = now_ms + OFFER_HOLD_UNTIL_REQUEST_MS;
  send_reply(server, TYPE_OFFER,
             get_pool_address_host_order(server, (uint32_t)index));
}

static void answer_request(sc_pico_dhcp_server* server, const uint8_t* mac,
                           const uint8_t* options, uint32_t options_length,
                           uint32_t now_ms) {
  uint8_t length = 0;
  const uint8_t* server_id =
    find_option(options, options_length, OPTION_SERVER_ID, &length);
  bool took_another_servers_offer =
    server_id != NULL &&
    length == 4 &&
    read_be32(server_id) != get_server_address_host_order(server);
  if(took_another_servers_offer) return;
  uint32_t wanted = read_be32(request + MESSAGE_CIADDR);
  const uint8_t* requested =
    find_option(options, options_length, OPTION_REQUESTED_ADDRESS, &length);
  if(requested != NULL && length == 4) wanted = read_be32(requested);

  int32_t index = find_index_of_address(server, wanted);
  if(index < 0) {
    send_reply(server, TYPE_NAK, 0);
    return;
  }
  sc_pico_dhcp_lease* entry = &server->pool[index];
  if(is_owner(entry, mac) == false && is_expired(entry, now_ms) == false) {
    send_reply(server, TYPE_NAK, 0);
    return;
  }
  memcpy(entry->mac, mac, MAC_BYTES);
  entry->is_offered_or_leased = true;
  entry->expires_ms = now_ms + LEASE_SECONDS * 1000u;
  send_reply(server, TYPE_ACK, wanted);
}

static void answer_release(sc_pico_dhcp_server* server, const uint8_t* mac) {
  int32_t index =
    find_index_of_address(server, read_be32(request + MESSAGE_CIADDR));
  if(index < 0) return;
  sc_pico_dhcp_lease* entry = &server->pool[index];
  if(is_owner(entry, mac)) entry->is_offered_or_leased = false;
}

static void receive_message(void* server_as_argument, struct udp_pcb* socket,
                            struct pbuf* p, const ip_addr_t* address,
                            u16_t port) {
  (void)socket;
  (void)address;
  (void)port;
  sc_pico_dhcp_server* server = server_as_argument;
  LWIP_ASSERT("dhcp: a message from outside the server's netif",
              ip_current_input_netif() == server->netif);
  uint32_t length = pbuf_copy_partial(p, request, sizeof request, 0);
  pbuf_free(p);
  if(length < MESSAGE_OPTIONS) return;
  if(request[MESSAGE_OP] != OP_REQUEST) return;
  if(request[MESSAGE_HTYPE] != HTYPE_ETHERNET) return;
  if(request[MESSAGE_HLEN] != MAC_BYTES) return;
  if(request[MESSAGE_COOKIE] != MAGIC_COOKIE[0] ||
     request[MESSAGE_COOKIE + 1] != MAGIC_COOKIE[1] ||
     request[MESSAGE_COOKIE + 2] != MAGIC_COOKIE[2] ||
     request[MESSAGE_COOKIE + 3] != MAGIC_COOKIE[3]) {
    return;
  }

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
      answer_discover(server, mac, now_ms);
      break;
    case TYPE_REQUEST:
      answer_request(server, mac, options, options_length, now_ms);
      break;
    case TYPE_RELEASE:
    case TYPE_DECLINE:
      answer_release(server, mac);
      break;
    default:
      break;
  }
}

static err_t bind_to_netif_address_beside_other_servers(struct udp_pcb* socket,
                                                        struct netif* netif) {
  err_t bound = udp_bind(socket, netif_ip_addr4(netif), SERVER_PORT);
  if(bound != ERR_OK) return bound;
  udp_bind_netif(socket, netif);
  return ERR_OK;
}

int32_t sc_pico_dhcp_start(sc_pico_dhcp_server* server, struct netif* netif,
                           bool offers_router_and_dns) {
  if(server->socket_or_null != NULL) return 0;
  struct udp_pcb* socket = udp_new_ip_type(IPADDR_TYPE_V4);
  if(socket == NULL) return -1;
  ip_set_option(socket, SOF_BROADCAST);
  if(bind_to_netif_address_beside_other_servers(socket, netif) != ERR_OK) {
    udp_remove(socket);
    return -1;
  }
  memset(server->pool, 0, sizeof server->pool);
  server->netif = netif;
  server->offers_router_and_dns = offers_router_and_dns;
  server->socket_or_null = socket;
  udp_recv(socket, receive_message, server);
  return 0;
}

void sc_pico_dhcp_stop(sc_pico_dhcp_server* server) {
  if(server->socket_or_null == NULL) return;
  udp_remove(server->socket_or_null);
  server->socket_or_null = NULL;
  server->netif = NULL;
}
