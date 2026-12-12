/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/timeouts.h"
#include "pico/time.h"
#include "pico/unique_id.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "sc_pico_usb_net.h"
#include "test/ftest.h"
#include "tusb.h"

#define FRAME_MAX_BYTES 2048
#define ETHERNET_HEADER_BYTES 14
#define ETHERNET_TYPE 12
#define ETHERNET_TYPE_IPV4 0x0800
#define ETHERNET_TYPE_ARP 0x0806
#define ARP_BYTES 28
#define ARP_OPERATION 6
#define ARP_SENDER_MAC 8
#define ARP_SENDER_ADDRESS 14
#define ARP_TARGET_ADDRESS 24
#define ARP_REQUEST 1
#define ARP_REPLY 2
#define IP_HEADER_BYTES 20
#define IP_PROTOCOL_UDP 17
#define UDP_HEADER_BYTES 8
#define BOOTP_OP 0
#define BOOTP_HTYPE 1
#define BOOTP_HLEN 2
#define BOOTP_YIADDR 16
#define BOOTP_CHADDR 28
#define BOOTP_COOKIE 236
#define BOOTP_OPTIONS 240
#define BOOTP_BYTES 300
#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define OPTION_PAD 0
#define OPTION_ROUTER 3
#define OPTION_DNS_SERVER 6
#define OPTION_MESSAGE_TYPE 53
#define OPTION_END 255
#define TYPE_DISCOVER 1
#define TYPE_OFFER 2
#define OP_REPLY 2
#define CHAIN_FIRST_BYTES 1000
#define CHAIN_SECOND_BYTES 400
#define STUB_MS_EACH_USB_TASK_TAKES 1
#define STUB_USB_TASK_CALLS_THAT_MEAN_A_HANG 100000
#define IS_LWIP_POLLED_BY_WIFI true
#define IS_LWIP_LEFT_TO_THE_USB_LINK false
#define STUB_MS_TO_THE_NEXT_LWIP_TIMER 100
#define LOG_LINE_BYTES 160
#define HOST_ALLOWS_NO_REMOTE_WAKEUP false
#define AFTER_A_WIFI_START_THAT_RAN_LWIP_INIT \
  "after-a-wifi-start-that-ran-lwip-init"
#define OFF_LOG_LINE "usb: off: the Wi-Fi network uses the cable's subnet"
#define ON_LOG_LINE "usb: on: the Wi-Fi network left the cable's subnet"

static const uint8_t STATION_ON_THE_CABLES_SUBNET[4] = {192, 168, 7, 50};
static const uint8_t STATION_ELSEWHERE[4] = {10, 20, 30, 40};
static const uint8_t STATION_ON_A_WIDER_SUBNET_HOLDING_THE_CABLES[4] = {
  192, 168, 200, 9};
static const uint8_t NETMASK_24[4] = {255, 255, 255, 0};
static const uint8_t NETMASK_16[4] = {255, 255, 0, 0};

static uint32_t stub_now_ms;
static uint32_t stub_sys_timeouts_init_calls;
static uint32_t stub_sys_check_timeouts_calls;
static uint32_t stub_recv_renew_calls;
static uint32_t stub_usb_task_calls;
static bool stub_is_usb_ready = true;
static bool stub_can_send = true;
static uint32_t stub_sent_frames;
static uint8_t stub_sent_frame[FRAME_MAX_BYTES];
static uint32_t stub_sent_frame_bytes;
static uint8_t stub_driver_frame[FRAME_MAX_BYTES];
static uint32_t stub_driver_frame_bytes;
static uint32_t stub_driver_frames_left;

static netif_input_fn lwip_input;
static uint32_t input_calls;
static uint8_t input_frame[FRAME_MAX_BYTES];
static uint32_t input_frame_bytes;
static uint32_t log_calls;
static char logged_line[LOG_LINE_BYTES];
static struct netif station;

u32_t sys_now(void) { return stub_now_ms; }

absolute_time_t get_absolute_time(void) {
  return (absolute_time_t)stub_now_ms * 1000u;
}

uint64_t to_us_since_boot(absolute_time_t t) { return t; }

void sys_timeouts_init(void) { stub_sys_timeouts_init_calls++; }

u32_t sys_timeouts_sleeptime(void) {
  if(stub_sys_timeouts_init_calls == 0) return SYS_TIMEOUTS_SLEEPTIME_INFINITE;
  return STUB_MS_TO_THE_NEXT_LWIP_TIMER;
}

void sc_pico_log(const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(logged_line, sizeof logged_line, format, arguments);
  va_end(arguments);
  log_calls++;
}

void sys_check_timeouts(void) { stub_sys_check_timeouts_calls++; }

bool tud_ready(void) { return stub_is_usb_ready; }

void tud_task(void) {
  stub_usb_task_calls++;
  stub_now_ms += STUB_MS_EACH_USB_TASK_TAKES;
  CHECK(stub_usb_task_calls < STUB_USB_TASK_CALLS_THAT_MEAN_A_HANG);
}

bool tud_network_can_xmit(uint16_t size) {
  (void)size;
  return stub_can_send;
}

void tud_network_xmit(void* ref, uint16_t arg) {
  stub_sent_frames++;
  memset(stub_sent_frame, 0, sizeof stub_sent_frame);
  stub_sent_frame_bytes = tud_network_xmit_cb(stub_sent_frame, ref, arg);
}

void tud_network_recv_renew(void) {
  stub_recv_renew_calls++;
  if(stub_driver_frames_left == 0) return;
  if(tud_network_recv_cb(stub_driver_frame, (uint16_t)stub_driver_frame_bytes))
    stub_driver_frames_left--;
}

void pico_get_unique_board_id(pico_unique_board_id_t* id_out) {
  for(uint32_t i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++)
    id_out->id[i] = (uint8_t)(0xA0 + i);
}

static ip4_addr_t make_address(const uint8_t bytes[4]) {
  ip4_addr_t address;
  IP4_ADDR(&address, bytes[0], bytes[1], bytes[2], bytes[3]);
  return address;
}

static err_t accept_and_forget_the_frame(struct netif* netif,
                                         struct pbuf* frame) {
  (void)netif;
  (void)frame;
  return ERR_OK;
}

static err_t set_up_station(struct netif* netif) {
  netif->name[0] = 'w';
  netif->name[1] = 'l';
  netif->mtu = 1500;
  netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_LINK_UP;
  netif->hwaddr_len = SC_PICO_USB_NET_MAC_BYTES;
  netif->output = etharp_output;
  netif->linkoutput = accept_and_forget_the_frame;
  return ERR_OK;
}

static void move_the_station_to(const uint8_t address_bytes[4],
                                const uint8_t netmask_bytes[4]) {
  ip4_addr_t address = make_address(address_bytes);
  ip4_addr_t netmask = make_address(netmask_bytes);
  netif_set_addr(&station, &address, &netmask, IP4_ADDR_ANY4);
}

static err_t count_then_hand_to_lwip(struct pbuf* frame, struct netif* netif) {
  input_calls++;
  input_frame_bytes =
    pbuf_copy_partial(frame, input_frame, sizeof input_frame, 0);
  return lwip_input(frame, netif);
}

static void forget_sent_and_received(void) {
  stub_sent_frames = 0;
  stub_sent_frame_bytes = 0;
  stub_recv_renew_calls = 0;
  input_calls = 0;
  input_frame_bytes = 0;
}

static void put_big_endian16(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value >> 8);
  at[1] = (uint8_t)value;
}

static uint32_t get_big_endian16(const uint8_t* at) {
  return ((uint32_t)at[0] << 8) | at[1];
}

static void put_ethernet_broadcast_from_host(uint8_t* frame, uint32_t type) {
  memset(frame, 0xff, 6);
  sc_pico_usb_net_host_mac(frame + 6);
  put_big_endian16(frame + ETHERNET_TYPE, type);
}

static uint32_t make_arp_request_for_the_pico(uint8_t* frame) {
  memset(frame, 0, ETHERNET_HEADER_BYTES + ARP_BYTES);
  put_ethernet_broadcast_from_host(frame, ETHERNET_TYPE_ARP);
  uint8_t* arp = frame + ETHERNET_HEADER_BYTES;
  put_big_endian16(arp + 0, 1);
  put_big_endian16(arp + 2, ETHERNET_TYPE_IPV4);
  arp[4] = 6;
  arp[5] = 4;
  put_big_endian16(arp + ARP_OPERATION, ARP_REQUEST);
  sc_pico_usb_net_host_mac(arp + ARP_SENDER_MAC);
  uint32_t pico = sc_pico_usb_net_address_network_order();
  memcpy(arp + ARP_SENDER_ADDRESS, &pico, 4);
  arp[ARP_SENDER_ADDRESS + 3] = SC_PICO_DHCP_FIRST_HOST;
  memcpy(arp + ARP_TARGET_ADDRESS, &pico, 4);
  return ETHERNET_HEADER_BYTES + ARP_BYTES;
}

static uint32_t make_dhcp_discover_from_the_host(uint8_t* frame) {
  uint32_t length =
    ETHERNET_HEADER_BYTES + IP_HEADER_BYTES + UDP_HEADER_BYTES + BOOTP_BYTES;
  memset(frame, 0, length);
  put_ethernet_broadcast_from_host(frame, ETHERNET_TYPE_IPV4);
  uint8_t* ip = frame + ETHERNET_HEADER_BYTES;
  ip[0] = 0x45;
  put_big_endian16(ip + 2, IP_HEADER_BYTES + UDP_HEADER_BYTES + BOOTP_BYTES);
  ip[8] = 64;
  ip[9] = IP_PROTOCOL_UDP;
  memset(ip + 16, 0xff, 4);
  uint8_t* udp = ip + IP_HEADER_BYTES;
  put_big_endian16(udp + 0, DHCP_CLIENT_PORT);
  put_big_endian16(udp + 2, DHCP_SERVER_PORT);
  put_big_endian16(udp + 4, UDP_HEADER_BYTES + BOOTP_BYTES);
  uint8_t* bootp = udp + UDP_HEADER_BYTES;
  bootp[BOOTP_OP] = 1;
  bootp[BOOTP_HTYPE] = 1;
  bootp[BOOTP_HLEN] = 6;
  sc_pico_usb_net_host_mac(bootp + BOOTP_CHADDR);
  static const uint8_t cookie[4] = {99, 130, 83, 99};
  memcpy(bootp + BOOTP_COOKIE, cookie, sizeof cookie);
  bootp[BOOTP_OPTIONS + 0] = OPTION_MESSAGE_TYPE;
  bootp[BOOTP_OPTIONS + 1] = 1;
  bootp[BOOTP_OPTIONS + 2] = TYPE_DISCOVER;
  bootp[BOOTP_OPTIONS + 3] = OPTION_END;
  return length;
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

static void test_lwip_started_once_whoever_ran_lwip_init(void) {
  CHECK(stub_sys_timeouts_init_calls == 1);
}

static void test_link_down_until_the_host_mounts(void) {
  struct netif* usb = sc_pico_usb_net_netif();
  CHECK(netif_is_up(usb));
  CHECK(netif_is_link_up(usb) == false);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(netif_is_link_up(usb) == false);
  CHECK(sc_pico_usb_net_is_up() == false);
  tud_mount_cb();
  CHECK(netif_is_link_up(usb) == false);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(netif_is_link_up(usb));
  CHECK(sc_pico_usb_net_is_up());
}

static void test_link_down_on_unmount_and_on_suspend(void) {
  struct netif* usb = sc_pico_usb_net_netif();
  tud_umount_cb();
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(netif_is_link_up(usb) == false);
  CHECK(sc_pico_usb_net_is_up() == false);
  tud_mount_cb();
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(netif_is_link_up(usb));
  tud_suspend_cb(HOST_ALLOWS_NO_REMOTE_WAKEUP);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(netif_is_link_up(usb) == false);
  CHECK(sc_pico_usb_net_is_up() == false);
  tud_resume_cb();
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(netif_is_link_up(usb));
  CHECK(sc_pico_usb_net_is_up());
}

static void test_usb_netif_is_never_default(void) {
  CHECK(netif_default != sc_pico_usb_net_netif());
}

static void test_the_link_address_is_the_netifs(void) {
  struct netif* usb = sc_pico_usb_net_netif();
  uint32_t address = sc_pico_usb_net_address_network_order();
  const uint8_t* bytes = (const uint8_t*)&address;
  CHECK(bytes[0] == 192 && bytes[1] == 168 && bytes[2] == 7 && bytes[3] == 1);
  CHECK(ip4_addr_get_u32(netif_ip4_addr(usb)) == address);
  CHECK((usb->flags & NETIF_FLAG_IGMP) != 0);
}

static void test_the_pico_side_mac_differs_from_the_hosts(void) {
  uint8_t host[SC_PICO_USB_NET_MAC_BYTES];
  sc_pico_usb_net_host_mac(host);
  struct netif* usb = sc_pico_usb_net_netif();
  CHECK(usb->hwaddr_len == SC_PICO_USB_NET_MAC_BYTES);
  CHECK(memcmp(usb->hwaddr, host, SC_PICO_USB_NET_MAC_BYTES) != 0);
  CHECK((host[0] & 0x03) == 0x02);
  CHECK((usb->hwaddr[0] & 0x03) == 0x02);
  CHECK(host[SC_PICO_USB_NET_MAC_BYTES - 1] ==
        0xA0 + PICO_UNIQUE_BOARD_ID_SIZE_BYTES - 1);
}

static void test_frame_reaches_lwip_on_poll_then_renews(void) {
  uint8_t request[FRAME_MAX_BYTES];
  uint32_t length = make_arp_request_for_the_pico(request);
  forget_sent_and_received();
  CHECK(tud_network_recv_cb(request, (uint16_t)length) == true);
  CHECK(tud_network_recv_cb(request, (uint16_t)length) == false);
  CHECK(input_calls == 0);
  CHECK(stub_recv_renew_calls == 0);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(input_calls == 1);
  CHECK(input_frame_bytes == length);
  CHECK(memcmp(input_frame, request, length) == 0);
  CHECK(stub_recv_renew_calls == 1);
  CHECK(stub_sent_frames == 1);
  CHECK(get_big_endian16(stub_sent_frame + ETHERNET_TYPE) == ETHERNET_TYPE_ARP);
  CHECK(
    get_big_endian16(stub_sent_frame + ETHERNET_HEADER_BYTES + ARP_OPERATION) ==
    ARP_REPLY);
}

static void test_dhcp_offer_over_the_cable_has_no_router_and_no_dns(void) {
  uint8_t discover[FRAME_MAX_BYTES];
  uint32_t length = make_dhcp_discover_from_the_host(discover);
  forget_sent_and_received();
  CHECK(tud_network_recv_cb(discover, (uint16_t)length) == true);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(stub_sent_frames == 1);
  CHECK(get_big_endian16(stub_sent_frame + ETHERNET_TYPE) ==
        ETHERNET_TYPE_IPV4);
  const uint8_t* bootp = stub_sent_frame +
                         ETHERNET_HEADER_BYTES +
                         IP_HEADER_BYTES +
                         UDP_HEADER_BYTES;
  CHECK(bootp[BOOTP_OP] == OP_REPLY);
  const uint8_t* type = find_option_or_null(bootp, OPTION_MESSAGE_TYPE);
  CHECK(type != NULL && type[2] == TYPE_OFFER);
  CHECK(bootp[BOOTP_YIADDR + 2] == 7);
  CHECK(bootp[BOOTP_YIADDR + 3] >= SC_PICO_DHCP_FIRST_HOST);
  CHECK(bootp[BOOTP_YIADDR + 3] <= SC_PICO_DHCP_LAST_HOST);
  CHECK(find_option_or_null(bootp, OPTION_ROUTER) == NULL);
  CHECK(find_option_or_null(bootp, OPTION_DNS_SERVER) == NULL);
}

static void test_xmit_copies_the_whole_chain(void) {
  struct pbuf* first = pbuf_alloc(PBUF_RAW, CHAIN_FIRST_BYTES, PBUF_RAM);
  struct pbuf* second = pbuf_alloc(PBUF_RAW, CHAIN_SECOND_BYTES, PBUF_RAM);
  CHECK(first != NULL && second != NULL);
  uint8_t* first_bytes = first->payload;
  uint8_t* second_bytes = second->payload;
  for(uint32_t i = 0; i < CHAIN_FIRST_BYTES; i++)
    first_bytes[i] = (uint8_t)(i % 251);
  for(uint32_t i = 0; i < CHAIN_SECOND_BYTES; i++)
    second_bytes[i] = (uint8_t)((CHAIN_FIRST_BYTES + i) % 251);
  pbuf_cat(first, second);
  forget_sent_and_received();
  struct netif* usb = sc_pico_usb_net_netif();
  CHECK(usb->linkoutput(usb, first) == ERR_OK);
  CHECK(stub_sent_frames == 1);
  CHECK(stub_sent_frame_bytes == CHAIN_FIRST_BYTES + CHAIN_SECOND_BYTES);
  bool is_in_order = true;
  for(uint32_t i = 0; i < stub_sent_frame_bytes; i++)
    is_in_order = is_in_order && stub_sent_frame[i] == (uint8_t)(i % 251);
  CHECK(is_in_order);
  pbuf_free(first);
}

static void test_link_output_refused_while_usb_not_ready(void) {
  struct pbuf* frame = pbuf_alloc(PBUF_RAW, CHAIN_SECOND_BYTES, PBUF_RAM);
  CHECK(frame != NULL);
  forget_sent_and_received();
  stub_is_usb_ready = false;
  struct netif* usb = sc_pico_usb_net_netif();
  CHECK(usb->linkoutput(usb, frame) == ERR_USE);
  CHECK(stub_sent_frames == 0);
  stub_is_usb_ready = true;
  pbuf_free(frame);
}

static void test_link_output_gives_up_on_a_host_that_stopped_reading(void) {
  struct pbuf* frame = pbuf_alloc(PBUF_RAW, CHAIN_SECOND_BYTES, PBUF_RAM);
  CHECK(frame != NULL);
  forget_sent_and_received();
  stub_can_send = false;
  stub_usb_task_calls = 0;
  struct netif* usb = sc_pico_usb_net_netif();
  CHECK(usb->linkoutput(usb, frame) == ERR_TIMEOUT);
  CHECK(stub_usb_task_calls > 0);
  CHECK(stub_usb_task_calls <=
        SC_PICO_USB_NET_SEND_WAIT_FOR_A_HOST_THAT_STOPPED_READING_MAX_MS /
            STUB_MS_EACH_USB_TASK_TAKES +
          1);
  CHECK(stub_sent_frames == 0);
  stub_can_send = true;
  pbuf_free(frame);
}

static void test_a_flood_of_frames_still_lets_the_poll_return(void) {
  const uint32_t frames_beyond_one_poll = 3;
  const uint32_t frames = SC_PICO_USB_NET_FRAMES_PER_POLL_SO_THE_LOOP_GOES_ON +
                          frames_beyond_one_poll;
  stub_driver_frame_bytes = make_arp_request_for_the_pico(stub_driver_frame);
  forget_sent_and_received();
  CHECK(tud_network_recv_cb(stub_driver_frame,
                            (uint16_t)stub_driver_frame_bytes) == true);
  stub_driver_frames_left = frames - 1;
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(input_calls == SC_PICO_USB_NET_FRAMES_PER_POLL_SO_THE_LOOP_GOES_ON);
  CHECK(sc_pico_usb_net_is_frame_left_for_the_next_poll() == true);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(input_calls == frames);
  CHECK(stub_driver_frames_left == 0);
  CHECK(stub_recv_renew_calls == frames);
  CHECK(sc_pico_usb_net_is_frame_left_for_the_next_poll() == false);
}

static void test_lwip_timers_run_without_wifi(void) {
  stub_sys_check_timeouts_calls = 0;
  sc_pico_usb_net_poll(IS_LWIP_LEFT_TO_THE_USB_LINK);
  CHECK(stub_sys_check_timeouts_calls == 1);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(stub_sys_check_timeouts_calls == 1);
}

static bool is_dhcp_offered_over_the_cable(void) {
  uint8_t discover[FRAME_MAX_BYTES];
  uint32_t length = make_dhcp_discover_from_the_host(discover);
  forget_sent_and_received();
  CHECK(tud_network_recv_cb(discover, (uint16_t)length) == true);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  return stub_sent_frames == 1;
}

static void test_off_while_the_station_uses_the_cables_subnet(void) {
  ip4_addr_t address = make_address(STATION_ELSEWHERE);
  ip4_addr_t netmask = make_address(NETMASK_24);
  CHECK(netif_add(&station, &address, &netmask, IP4_ADDR_ANY4, NULL,
                  set_up_station, netif_input) != NULL);
  netif_set_up(&station);
  log_calls = 0;
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(log_calls == 0);
  CHECK(sc_pico_usb_net_is_up());
  move_the_station_to(STATION_ON_THE_CABLES_SUBNET, NETMASK_24);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  struct netif* usb = sc_pico_usb_net_netif();
  CHECK(netif_is_up(usb) == false);
  CHECK(sc_pico_usb_net_is_up() == false);
  CHECK(log_calls == 1);
  CHECK(strcmp(logged_line, OFF_LOG_LINE) == 0);
  CHECK(is_dhcp_offered_over_the_cable() == false);
  CHECK(input_calls == 0);
  struct pbuf* frame = pbuf_alloc(PBUF_RAW, CHAIN_SECOND_BYTES, PBUF_RAM);
  CHECK(frame != NULL);
  CHECK(usb->linkoutput(usb, frame) == ERR_USE);
  pbuf_free(frame);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(log_calls == 1);
}

static void test_on_again_once_the_station_leaves_the_cables_subnet(void) {
  move_the_station_to(STATION_ELSEWHERE, NETMASK_24);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(sc_pico_usb_net_is_up());
  CHECK(log_calls == 2);
  CHECK(strcmp(logged_line, ON_LOG_LINE) == 0);
  CHECK(is_dhcp_offered_over_the_cable());
}

static void test_off_while_a_wider_station_subnet_holds_the_cables(void) {
  move_the_station_to(STATION_ON_A_WIDER_SUBNET_HOLDING_THE_CABLES, NETMASK_16);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(sc_pico_usb_net_is_up() == false);
  CHECK(strcmp(logged_line, OFF_LOG_LINE) == 0);
  netif_set_down(&station);
  sc_pico_usb_net_poll(IS_LWIP_POLLED_BY_WIFI);
  CHECK(sc_pico_usb_net_is_up());
  CHECK(strcmp(logged_line, ON_LOG_LINE) == 0);
  CHECK(is_dhcp_offered_over_the_cable());
}

int main(int argument_count, char** arguments) {
  bool is_after_a_wifi_start_that_ran_lwip_init =
    argument_count > 1 &&
    strcmp(arguments[1], AFTER_A_WIFI_START_THAT_RAN_LWIP_INIT) == 0;
  if(is_after_a_wifi_start_that_ran_lwip_init) lwip_init();
  CHECK(sc_pico_usb_net_start() == 0);
  struct netif* usb = sc_pico_usb_net_netif();
  lwip_input = usb->input;
  usb->input = count_then_hand_to_lwip;
  test_lwip_started_once_whoever_ran_lwip_init();
  test_link_down_until_the_host_mounts();
  test_usb_netif_is_never_default();
  test_the_link_address_is_the_netifs();
  test_the_pico_side_mac_differs_from_the_hosts();
  test_frame_reaches_lwip_on_poll_then_renews();
  test_dhcp_offer_over_the_cable_has_no_router_and_no_dns();
  test_xmit_copies_the_whole_chain();
  test_link_output_refused_while_usb_not_ready();
  test_link_output_gives_up_on_a_host_that_stopped_reading();
  test_a_flood_of_frames_still_lets_the_poll_return();
  test_lwip_timers_run_without_wifi();
  test_link_down_on_unmount_and_on_suspend();
  test_off_while_the_station_uses_the_cables_subnet();
  test_on_again_once_the_station_leaves_the_cables_subnet();
  test_off_while_a_wider_station_subnet_holds_the_cables();
  return TEST_DONE();
}
