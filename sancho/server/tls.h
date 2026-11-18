/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_TLS_H
#define FTWEBD_TLS_H

/* ftwebd's https (mbedTLS 3.6 or 4.x, as net.c): a self-signed
 * certificate made on this machine, the page's one-time browser warning
 * per device, and plain http on the same port answered with a 301 to
 * https. The page needs a secure context (OPFS, the File System Access
 * API); plain http on a LAN IP is not one.
 *
 * Memory: mbedTLS sizes a connection's record buffers at build time
 * (MBEDTLS_SSL_IN_CONTENT_LEN, MBEDTLS_SSL_OUT_CONTENT_LEN, 16 KB each
 * here); there is no per-configuration size (the max_fragment_length
 * extension is the client's to ask for, and browsers do not). The
 * RP2350's own mbedtls_config.h sets OUT to 4096 (Sancho's records go
 * out in 4 KB TLS records; its handshake messages fit: the certificate
 * is one P-256 key and a few names) and keeps IN at 16384 (a browser
 * sends records up to 16 KB).
 *
 * <dir>/sancho.key (ECDSA P-256, 0600) and <dir>/sancho.crt (CN Sancho,
 * 10 years; subjectAltName: every non-loopback IPv4 address of the
 * machine, 127.0.0.1, localhost, the host name and <host>.local) are
 * made at start when missing, unreadable, not a pair, or when one of
 * the machine's addresses is not in the certificate (a new DHCP lease:
 * the next start makes a new one, and each device warns once more).
 *
 * Built without FTWEBD_TLS (Windows: build.bat) only the pure check
 * below is real: tls_init fails and ftwebd serves plain http. */

#include <stdbool.h>
#include <stddef.h>

#include "http.h"

/* the server's key and certificate in dir, made or remade as above;
 * 0, or -1 with the reason on stderr */
int tls_init(const char* dir);

/* What the first bytes of a new connection were. */
typedef enum {
  TLS_OPENED, /* a handshake: c reads and writes TLS */
  TLS_PLAIN,  /* plain http: c stays plain (answer with a redirect) */
  TLS_FAILED  /* the peer went, stalled or failed the handshake */
} tls_open_result;

/* c's first byte (a ClientHello starts 0x16) decides; c->io and c->tls
 * set for TLS_OPENED */
tls_open_result tls_open(http_conn* c);
/* the TLS session's close_notify and its memory (plain: nothing); the
 * socket is the caller's */
void tls_close(http_conn* c);

/* mbedTLS one call at a time, ftwebd's https and net.c's client alike
 * (PSA is global; the dev box's 4.x has no MBEDTLS_THREADING_C). Held
 * around each mbedTLS call only: the bios let go while they wait on
 * their socket, so a long upload never holds the page's connections. */
void tls_lock(void);
void tls_unlock(void);

/* Does a certificate naming san[0..san_count) (IPv4 addresses as
 * dotted text, DNS names as text) still cover every address in
 * ips[0..ip_count)? false: make a new one. No san: false. */
bool tls_san_covers(const char* const* san, size_t san_count,
                    const char* const* ips, size_t ip_count);

#endif
