/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_TIMERS 0
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0

#define SC_PICO_FULL_SEND_WINDOWS_AT_ONCE 1
#define SC_PICO_HEAP_LEFT_FOR_ACKS_AND_CONTROL 12000
#define MEM_ALIGNMENT 8
#define MEM_SIZE                                     \
  (SC_PICO_FULL_SEND_WINDOWS_AT_ONCE * TCP_SND_BUF + \
   SC_PICO_HEAP_LEFT_FOR_ACKS_AND_CONTROL)

#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_ARP 0
#define LWIP_ETHERNET 0
#define LWIP_ICMP 0
#define LWIP_RAW 0
#define LWIP_UDP 0
#define LWIP_TCP 1
#define LWIP_DHCP 0
#define LWIP_DNS 0
#define IP_REASSEMBLY 0
#define IP_FRAG 0
#define LWIP_NETIF_LOOPBACK 1
#define LWIP_HAVE_LOOPIF 1

#define TCP_MSS 1460
#define TCP_WND (4 * TCP_MSS)
#define TCP_SND_BUF (8 * TCP_MSS)
#define TCP_SND_QUEUELEN (4 * TCP_SND_BUF / TCP_MSS)
#define MEMP_NUM_TCP_SEG (2 * TCP_SND_QUEUELEN)
#define MEMP_NUM_TCP_PCB 16
#define MEMP_NUM_TCP_PCB_LISTEN 8
#define TCP_LISTEN_BACKLOG 1
#define PBUF_POOL_SIZE 32
#define MEMP_NUM_PBUF 32

#define LWIP_STATS 0

#endif
