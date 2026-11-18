/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_NET_H
#define FTWEBD_NET_H

/* sc_net_ops on POSIX sockets (getaddrinfo, poll timeouts) with mbedTLS
 * for https (the CA chain from ca_file, the host name checked; no
 * unverified fallback). Plain http only to a LAN address (output spec
 * 4): loopback, 10/8, 172.16/12, 192.168/16, 169.254/16, 100.64/10
 * (Tailscale's CGNAT), fc00::/7 (Tailscale's fd7a:115c:a1e0::/48 in
 * it), fe80::/10. Built without FTWEBD_TLS: https is refused ("TLS not built
 * in"). Windows (build.bat) links net_win.c instead, which refuses every
 * connect.
 *
 * There is one connection in the process: a connect waits until the
 * connection before it is closed. POST /api/target/test refuses during
 * a job, so the probe and the archive executor do not meet in practice;
 * the wait only orders two probes. The quick-scan relay never waits: it
 * holds the connection for its whole request (net_try_hold) or is
 * refused at once. */

#include <stdbool.h>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

#include "sc_net.h"

/* ca_file: PEM roots (ftwebd --ca-file; default the system bundle),
 * read at the first https connect */
sc_net_ops net_posix_ops(const char* ca_file);

/* The one connection taken for a whole request: 0, or -1 at once when
 * another holds it (an archive upload, a probe). Then net_held_ops'
 * connect and close leave the hold; net_release ends it. */
int32_t net_try_hold(void);
sc_net_ops net_held_ops(const char* ca_file);
void net_release(void);

/* Is the address a LAN one (the list above; IPv4-mapped IPv6 as its
 * IPv4)? For plain http and the tests. */
bool net_is_lan_address(const struct sockaddr* address);

#endif
