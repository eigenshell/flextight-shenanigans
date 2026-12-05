/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_PICO_USB_NET_H
#define SC_PICO_USB_NET_H

#include <stdbool.h>
#include <stdint.h>

#define SC_PICO_USB_NET_MAC_BYTES 6
#define SC_PICO_USB_NET_SEND_WAIT_FOR_A_HOST_THAT_STOPPED_READING_MAX_MS 50
#define SC_PICO_USB_NET_FRAMES_PER_POLL_SO_THE_LOOP_GOES_ON 8

struct netif;

int32_t sc_pico_usb_net_start(void);

void sc_pico_usb_net_poll(bool is_lwip_polled_by_wifi);

bool sc_pico_usb_net_is_frame_left_for_the_next_poll(void);

bool sc_pico_usb_net_is_up(void);

struct netif* sc_pico_usb_net_netif(void);

uint32_t sc_pico_usb_net_address_network_order(void);

void sc_pico_usb_net_host_mac(uint8_t host_mac[SC_PICO_USB_NET_MAC_BYTES]);

#endif
