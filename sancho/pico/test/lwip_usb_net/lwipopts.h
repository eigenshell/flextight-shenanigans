/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_TIMERS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0

#define MEM_ALIGNMENT 8
#define MEM_SIZE 16000

#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define LWIP_ICMP 0
#define LWIP_RAW 0
#define LWIP_UDP 1
#define LWIP_TCP 0
#define LWIP_IGMP 1
#define LWIP_DHCP 0
#define LWIP_IP_ACCEPT_UDP_PORT(port) ((port) == PP_NTOHS(68))
#define LWIP_DNS 0
#define IP_REASSEMBLY 0
#define IP_FRAG 0

#define CHECKSUM_CHECK_IP 0
#define CHECKSUM_CHECK_UDP 0

#define LWIP_STATS 0

#endif
