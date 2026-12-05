/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_usb_net.h"

#include <pico/unique_id.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lwip/err.h"
#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/prot/ethernet.h"
#include "lwip/sys.h"
#include "lwip/timeouts.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "tusb.h"

#define LOCALLY_ADMINISTERED_UNICAST_FIRST_BYTE_FOR_THE_HOST 0x02
#define LOCALLY_ADMINISTERED_UNICAST_FIRST_BYTE_FOR_THE_PICO 0x06
_Static_assert(LOCALLY_ADMINISTERED_UNICAST_FIRST_BYTE_FOR_THE_HOST !=
                 LOCALLY_ADMINISTERED_UNICAST_FIRST_BYTE_FOR_THE_PICO,
               "the two ends of the cable need different MACs");
_Static_assert(SC_PICO_USB_NET_MAC_BYTES == ETH_HWADDR_LEN,
               "the link carries Ethernet frames");
#define MAC_BYTES_AFTER_THE_FIRST (SC_PICO_USB_NET_MAC_BYTES - 1)
_Static_assert(PICO_UNIQUE_BOARD_ID_SIZE_BYTES >= MAC_BYTES_AFTER_THE_FIRST,
               "the board id fills the MAC after its first byte");
#define THE_PICO_TAKES_OVER_THE_HOSTS_INTERNET_AND_DNS false
#define XMIT_ARGUMENT_UNUSED 0
_Static_assert(LWIP_TIMERS&& LWIP_ARP,
               "lwip_init arms the cyclic ARP timer: a waiting timer says it "
               "ran, also inside a cyw43_arch_init that then failed");

static const uint8_t PICO_ADDRESS_ON_THE_CABLE[4] = {192, 168, 7, 1};
static const uint8_t NETMASK_OF_THE_CABLE[4] = {255, 255, 255, 0};

static struct netif usb_netif;
static sc_pico_dhcp_server usb_dhcp;
static struct pbuf* taken_frame_or_null_when_dropped;
static bool is_renew_owed_for_a_taken_frame;
static bool is_started;
static bool is_configured_by_the_host;
static bool is_suspended_by_the_host;
static bool is_off_while_wifi_uses_the_cable_subnet;

static ip4_addr_t make_address(const uint8_t bytes[4]) {
  ip4_addr_t address;
  IP4_ADDR(&address, bytes[0], bytes[1], bytes[2], bytes[3]);
  return address;
}

static void write_pico_side_mac(uint8_t mac[SC_PICO_USB_NET_MAC_BYTES]) {
  sc_pico_usb_net_host_mac(mac);
  mac[0] = LOCALLY_ADMINISTERED_UNICAST_FIRST_BYTE_FOR_THE_PICO;
}

static err_t send_frame_over_usb(struct netif* netif, struct pbuf* frame) {
  uint32_t started_ms = sys_now();
  for(;;) {
    if(netif_is_up(netif) == false || tud_ready() == false) return ERR_USE;
    if(tud_network_can_xmit(frame->tot_len)) {
      tud_network_xmit(frame, XMIT_ARGUMENT_UNUSED);
      return ERR_OK;
    }
    if(sys_now() - started_ms >=
       SC_PICO_USB_NET_SEND_WAIT_FOR_A_HOST_THAT_STOPPED_READING_MAX_MS) {
      return ERR_TIMEOUT;
    }
    tud_task();
  }
}

static err_t set_up_usb_netif(struct netif* netif) {
  netif->name[0] = 'u';
  netif->name[1] = 's';
  netif->mtu = CFG_TUD_NET_MTU - SIZEOF_ETH_HDR;
  netif->flags = NETIF_FLAG_BROADCAST |
                 NETIF_FLAG_ETHARP |
                 NETIF_FLAG_ETHERNET |
                 NETIF_FLAG_IGMP;
  netif->hwaddr_len = SC_PICO_USB_NET_MAC_BYTES;
  write_pico_side_mac(netif->hwaddr);
  netif->output = etharp_output;
  netif->linkoutput = send_frame_over_usb;
  return ERR_OK;
}

static struct pbuf* copy_frame_or_null_when_dropped(const uint8_t* frame,
                                                    uint16_t length_bytes) {
  if(is_started == false || netif_is_up(&usb_netif) == false) return NULL;
  if(length_bytes == 0) return NULL;
  struct pbuf* copy = pbuf_alloc(PBUF_RAW, length_bytes, PBUF_POOL);
  if(copy == NULL) return NULL;
  if(pbuf_take(copy, frame, length_bytes) != ERR_OK) {
    pbuf_free(copy);
    return NULL;
  }
  return copy;
}

bool tud_network_recv_cb(const uint8_t* frame, uint16_t length_bytes) {
  bool is_taken = is_renew_owed_for_a_taken_frame == false;
  if(is_taken) {
    is_renew_owed_for_a_taken_frame = true;
    taken_frame_or_null_when_dropped =
      copy_frame_or_null_when_dropped(frame, length_bytes);
  }
  return is_taken;
}

uint16_t tud_network_xmit_cb(uint8_t* destination, void* frame_as_reference,
                             uint16_t unused_argument) {
  (void)unused_argument;
  struct pbuf* frame = frame_as_reference;
  return pbuf_copy_partial(frame, destination, frame->tot_len, 0);
}

static void hand_taken_frames_to_lwip_renewing_each(void) {
  uint32_t handed = 0;
  while(is_renew_owed_for_a_taken_frame &&
        handed < SC_PICO_USB_NET_FRAMES_PER_POLL_SO_THE_LOOP_GOES_ON) {
    struct pbuf* frame = taken_frame_or_null_when_dropped;
    taken_frame_or_null_when_dropped = NULL;
    is_renew_owed_for_a_taken_frame = false;
    if(frame != NULL && usb_netif.input(frame, &usb_netif) != ERR_OK)
      pbuf_free(frame);
    tud_network_recv_renew();
    handed++;
  }
}

void tud_mount_cb(void) {
  is_configured_by_the_host = true;
  is_suspended_by_the_host = false;
}

void tud_umount_cb(void) { is_configured_by_the_host = false; }

void tud_suspend_cb(bool is_remote_wakeup_allowed) {
  (void)is_remote_wakeup_allowed;
  is_suspended_by_the_host = true;
}

void tud_resume_cb(void) { is_suspended_by_the_host = false; }

static void follow_the_host_on_the_cable(void) {
  bool is_host_reading =
    is_configured_by_the_host && is_suspended_by_the_host == false;
  if(is_host_reading == netif_is_link_up(&usb_netif)) return;
  if(is_host_reading) {
    netif_set_link_up(&usb_netif);
  } else {
    netif_set_link_down(&usb_netif);
  }
}

static bool do_subnets_overlap(const struct netif* one,
                               const struct netif* other) {
  uint32_t shared_netmask = ip4_addr_get_u32(netif_ip4_netmask(one)) &
                            ip4_addr_get_u32(netif_ip4_netmask(other));
  uint32_t differing_bits = ip4_addr_get_u32(netif_ip4_addr(one)) ^
                            ip4_addr_get_u32(netif_ip4_addr(other));
  return (differing_bits & shared_netmask) == 0;
}

static bool does_wifi_use_the_cable_subnet(void) {
  struct netif* other;
  NETIF_FOREACH(other) {
    if(other == &usb_netif || netif_is_up(other) == false) continue;
    if(ip4_addr_isany_val(*netif_ip4_addr(other))) continue;
    if(do_subnets_overlap(&usb_netif, other)) return true;
  }
  return false;
}

static int32_t start_dhcp_over_the_cable(void) {
  return sc_pico_dhcp_start(&usb_dhcp, &usb_netif,
                            THE_PICO_TAKES_OVER_THE_HOSTS_INTERNET_AND_DNS);
}

static void stay_off_while_wifi_uses_the_cable_subnet(void) {
  bool is_subnet_taken = does_wifi_use_the_cable_subnet();
  if(is_subnet_taken == is_off_while_wifi_uses_the_cable_subnet) return;
  is_off_while_wifi_uses_the_cable_subnet = is_subnet_taken;
  if(is_subnet_taken) {
    sc_pico_dhcp_stop(&usb_dhcp);
    netif_set_down(&usb_netif);
    sc_pico_log("usb: off: the Wi-Fi network uses the cable's subnet");
    return;
  }
  netif_set_up(&usb_netif);
  sc_pico_log("usb: on: the Wi-Fi network left the cable's subnet");
  if(start_dhcp_over_the_cable() != 0)
    sc_pico_log("usb: no DHCP over the cable");
}

static bool has_lwip_init_armed_its_cyclic_timers(void) {
  return sys_timeouts_sleeptime() != SYS_TIMEOUTS_SLEEPTIME_INFINITE;
}

int32_t sc_pico_usb_net_start(void) {
  if(is_started) return 0;
  if(has_lwip_init_armed_its_cyclic_timers() == false) lwip_init();
  ip4_addr_t address = make_address(PICO_ADDRESS_ON_THE_CABLE);
  ip4_addr_t netmask = make_address(NETMASK_OF_THE_CABLE);
  if(netif_add(&usb_netif, &address, &netmask, IP4_ADDR_ANY4, NULL,
               set_up_usb_netif, netif_input) == NULL) {
    return -1;
  }
  netif_set_up(&usb_netif);
  is_started = true;
  return start_dhcp_over_the_cable();
}

void sc_pico_usb_net_poll(bool is_lwip_polled_by_wifi) {
  if(is_started == false) return;
  follow_the_host_on_the_cable();
  stay_off_while_wifi_uses_the_cable_subnet();
  hand_taken_frames_to_lwip_renewing_each();
  if(is_lwip_polled_by_wifi == false) sys_check_timeouts();
}

bool sc_pico_usb_net_is_frame_left_for_the_next_poll(void) {
  return is_started && is_renew_owed_for_a_taken_frame;
}

bool sc_pico_usb_net_is_up(void) {
  return is_started && netif_is_up(&usb_netif) && netif_is_link_up(&usb_netif);
}

struct netif* sc_pico_usb_net_netif(void) { return &usb_netif; }

uint32_t sc_pico_usb_net_address_network_order(void) {
  ip4_addr_t address = make_address(PICO_ADDRESS_ON_THE_CABLE);
  return ip4_addr_get_u32(&address);
}

void sc_pico_usb_net_host_mac(uint8_t host_mac[SC_PICO_USB_NET_MAC_BYTES]) {
  pico_unique_board_id_t board;
  pico_get_unique_board_id(&board);
  const uint8_t* last_board_bytes =
    board.id + PICO_UNIQUE_BOARD_ID_SIZE_BYTES - MAC_BYTES_AFTER_THE_FIRST;
  host_mac[0] = LOCALLY_ADMINISTERED_UNICAST_FIRST_BYTE_FOR_THE_HOST;
  memcpy(host_mac + 1, last_board_bytes, MAC_BYTES_AFTER_THE_FIRST);
}
