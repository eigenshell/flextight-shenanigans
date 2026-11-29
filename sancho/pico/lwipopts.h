/* SPDX-License-Identifier: GPL-2.0-or-later */
/* lwIP for Sancho's Pico firmware: NO_SYS (polled from the main loop
 * through cyw43_arch_poll), IPv4, two interfaces (the setup AP and the
 * station), raw API only. Sized for the setup portal: a few
 * small HTTP exchanges at a time, one gzipped page under 8 KB. */
#ifndef LWIPOPTS_H
#define LWIPOPTS_H

/* no OS: lwIP runs inside cyw43_arch_poll(), never on its own thread */
#define NO_SYS 1
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0

/* lwIP's own heap (TCP headers, DHCP and DNS replies), word aligned */
#define MEM_LIBC_MALLOC 0
#define MEM_ALIGNMENT 4
#define MEM_SIZE 16000

/* received frames: the CYW43 driver copies each into one pool buffer */
#define PBUF_POOL_SIZE 16
/* pbufs that point at our own memory (tcp_write without copy) */
#define MEMP_NUM_PBUF 32
/* sockets: DHCP client and server, DNS client and server, spares */
#define MEMP_NUM_UDP_PCB 6
/* the portal's connections plus some in TIME_WAIT */
#define MEMP_NUM_TCP_PCB 10
#define MEMP_NUM_TCP_PCB_LISTEN 2
#define MEMP_NUM_TCP_SEG 32
#define MEMP_NUM_ARP_QUEUE 10

#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define LWIP_ICMP 1
#define LWIP_RAW 1
#define LWIP_UDP 1
#define LWIP_TCP 1
/* the station's address; the AP's is fixed (192.168.4.1) */
#define LWIP_DHCP 1
#define DHCP_DOES_ARP_CHECK 0
#define LWIP_DHCP_DOES_ACD_CHECK 0
/* the resolver (a later check-in); the AP's DNS server is our own */
#define LWIP_DNS 1

#define TCP_MSS 1460
/* a request is small; a reply (page + headers) fits the send buffer */
#define TCP_WND (4 * TCP_MSS)
#define TCP_SND_BUF (8 * TCP_MSS)
#define TCP_SND_QUEUELEN 24
#define TCP_LISTEN_BACKLOG 1
#define LWIP_TCP_KEEPALIVE 1

#define LWIP_NETIF_STATUS_CALLBACK 1
#define LWIP_NETIF_LINK_CALLBACK 1
#define LWIP_NETIF_HOSTNAME 1
#define LWIP_NETIF_TX_SINGLE_PBUF 1

/* the RP2350 has no checksum offload; algorithm 3 is the fastest C one */
#define LWIP_CHKSUM_ALGORITHM 3

#define MEM_STATS 0
#define SYS_STATS 0
#define MEMP_STATS 0
#define LINK_STATS 0

/* The server firmware (SC_PICO_SERVER, the Pico port, Part D): HTTPS on
 * port 443 for a browser's six connections at once (four served, the
 * rest waiting, sc_pico_server.h), the page's 540 KB going out, the
 * data socket's records; sancho.local by mDNS. Its sends are copied
 * into lwIP's heap (TCP_WRITE_FLAG_COPY): MEM_SIZE holds the four
 * send buffers. */
#ifdef SC_PICO_SERVER
#undef MEM_SIZE
#define MEM_SIZE 26000
#undef MEMP_NUM_TCP_PCB
#define MEMP_NUM_TCP_PCB 20
#undef MEMP_NUM_TCP_PCB_LISTEN
#define MEMP_NUM_TCP_PCB_LISTEN 3
#undef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG 64
#undef TCP_SND_BUF
#define TCP_SND_BUF (4 * TCP_MSS)
#undef TCP_SND_QUEUELEN
#define TCP_SND_QUEUELEN (4 * TCP_SND_BUF / TCP_MSS)
#undef MEMP_NUM_UDP_PCB
#define MEMP_NUM_UDP_PCB 8
#define LWIP_IGMP 1
#define LWIP_MDNS_RESPONDER 1
#define LWIP_NUM_NETIF_CLIENT_DATA 1
#define MDNS_MAX_SERVICES 1
#define MEMP_NUM_SYS_TIMEOUT (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 8)
#endif

#endif
