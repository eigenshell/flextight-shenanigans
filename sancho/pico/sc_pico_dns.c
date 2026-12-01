/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lwip/ip.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "sc_pico_net.h"

#define DNS_PORT 53
#define UDP_MESSAGE_MAX_BYTES 512
#define HEADER_BYTES 12
#define HEADER_FLAGS 2
#define HEADER_QDCOUNT 4
#define HEADER_ANCOUNT 6
#define HEADER_NSCOUNT 8
#define HEADER_ARCOUNT 10
#define FLAG_RESPONSE 0x80u
#define FLAG_OPCODE_MASK 0x78u
#define FLAG_AUTHORITATIVE 0x04u
#define FLAG_RECURSION_DESIRED 0x01u
#define RCODE_NOT_IMPLEMENTED 4
#define TYPE_A 1
#define TYPE_ANY 255
#define CLASS_IN 1
#define ANSWER_TTL_SECONDS 10
#define ANSWER_BYTES 16
#define LABEL_POINTER_BITS 0xC0u
#define NAME_POINTER_FLAG 0xC000u
#define POINTER_TO_QUESTION (NAME_POINTER_FLAG | HEADER_BYTES)
#define QUESTION_TYPE_AND_CLASS_BYTES 4

static struct udp_pcb* server_socket = NULL;
static struct netif* ap_interface = NULL;
static uint8_t message[UDP_MESSAGE_MAX_BYTES + ANSWER_BYTES];
_Static_assert(sizeof message <= 0xffff, "a reply fits a pbuf's u16 length");

static uint16_t read_be16(const uint8_t* bytes) {
  return (uint16_t)((bytes[0] << 8) | bytes[1]);
}

static void write_be16(uint8_t* bytes, uint16_t value) {
  bytes[0] = (uint8_t)(value >> 8);
  bytes[1] = (uint8_t)value;
}

static uint32_t find_question_name_end_or_zero(uint32_t length) {
  uint32_t at = HEADER_BYTES;
  while(at < length) {
    uint8_t label = message[at];
    if(label == 0) return at + 1;
    if((label & LABEL_POINTER_BITS) != 0) return 0;
    at += 1u + label;
  }
  return 0;
}

static void receive_query(void* arg, struct udp_pcb* socket, struct pbuf* p,
                          const ip_addr_t* address, u16_t port) {
  (void)arg;
  (void)socket;
  if(ip_current_input_netif() != ap_interface) {
    pbuf_free(p);
    return;
  }
  uint32_t length = pbuf_copy_partial(p, message, UDP_MESSAGE_MAX_BYTES, 0);
  pbuf_free(p);
  if(length < HEADER_BYTES) return;
  if((message[HEADER_FLAGS] & FLAG_RESPONSE) != 0) return;
  if(read_be16(message + HEADER_QDCOUNT) == 0) return;

  bool is_standard_query = (message[HEADER_FLAGS] & FLAG_OPCODE_MASK) == 0;
  uint32_t name_end = find_question_name_end_or_zero(length);
  uint32_t question_end = name_end + QUESTION_TYPE_AND_CLASS_BYTES;
  if(name_end == 0 || question_end > length) return;
  uint16_t type = read_be16(message + name_end);
  uint16_t query_class = read_be16(message + name_end + 2);
  bool is_answered = is_standard_query &&
                     query_class == CLASS_IN &&
                     (type == TYPE_A || type == TYPE_ANY);

  uint8_t recursion = message[HEADER_FLAGS] & FLAG_RECURSION_DESIRED;
  message[HEADER_FLAGS] = FLAG_RESPONSE |
                          FLAG_AUTHORITATIVE |
                          recursion |
                          (message[HEADER_FLAGS] & FLAG_OPCODE_MASK);
  message[HEADER_FLAGS + 1] = is_standard_query ? 0 : RCODE_NOT_IMPLEMENTED;
  write_be16(message + HEADER_QDCOUNT, 1);
  write_be16(message + HEADER_ANCOUNT, is_answered ? 1 : 0);
  write_be16(message + HEADER_NSCOUNT, 0);
  write_be16(message + HEADER_ARCOUNT, 0);
  uint32_t reply_length = question_end;
  if(is_answered) {
    uint8_t* answer = message + question_end;
    write_be16(answer + 0, POINTER_TO_QUESTION);
    write_be16(answer + 2, TYPE_A);
    write_be16(answer + 4, CLASS_IN);
    write_be16(answer + 6, 0);
    write_be16(answer + 8, ANSWER_TTL_SECONDS);
    write_be16(answer + 10, 4);
    memcpy(answer + 12, netif_ip4_addr(ap_interface), 4);
    reply_length += ANSWER_BYTES;
  }

  struct pbuf* reply =
    pbuf_alloc(PBUF_TRANSPORT, (u16_t)reply_length, PBUF_RAM);
  if(reply == NULL) return;
  memcpy(reply->payload, message, reply_length);
  udp_sendto_if(server_socket, reply, address, port, ap_interface);
  pbuf_free(reply);
}

int32_t sc_pico_dns_start(struct netif* ap) {
  if(server_socket != NULL) return 0;
  struct udp_pcb* socket = udp_new_ip_type(IPADDR_TYPE_V4);
  if(socket == NULL) return -1;
  if(udp_bind(socket, IP4_ADDR_ANY, DNS_PORT) != ERR_OK) {
    udp_remove(socket);
    return -1;
  }
  udp_bind_netif(socket, ap);
  ap_interface = ap;
  server_socket = socket;
  udp_recv(socket, receive_query, NULL);
  return 0;
}

void sc_pico_dns_stop(void) {
  if(server_socket == NULL) return;
  udp_remove(server_socket);
  server_socket = NULL;
  ap_interface = NULL;
}
