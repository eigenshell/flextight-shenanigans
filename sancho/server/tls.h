/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_TLS_H
#define FTWEBD_TLS_H

/* ftwebd's https (mbedTLS 3.6 or 4.x): a self-signed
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
 * the next start makes a new one, and each device warns once more). */

#include <stdbool.h>
#include <stddef.h>

/* the server's key and certificate in dir, made or remade as above;
 * 0, or -1 with the reason on stderr */
int tls_init(const char* dir);

/* A connection's TLS, stepped by ftwebd's loop (loop.h): its socket is
 * read and written without waiting, so each call does what it can and
 * says TLS_AGAIN for the rest. */
typedef struct tls_session tls_session;

/* a step's "not now": the socket's bytes (or, *wants_write, its room)
 * first */
#define TLS_AGAIN (-2)
/* a new connection's first byte and its handshake take this long at
 * most */
#define TLS_HANDSHAKE_MS 10000

/* What a new connection's first byte (peeked: a ClientHello starts
 * 0x16) says. */
typedef enum {
  TLS_FIRST_WAIT,  /* none yet */
  TLS_FIRST_TLS,   /* a handshake */
  TLS_FIRST_PLAIN, /* plain http (answered with a redirect) */
  TLS_FIRST_GONE   /* the peer went */
} tls_first;
tls_first tls_peek_first(int fd);

/* A session on fd (after TLS_FIRST_TLS); NULL: no memory. */
tls_session* tls_start(int fd);

/* The handshake a step on: 0 done, TLS_AGAIN, or -1 (failed). */
int tls_handshake(tls_session* t, bool* wants_write);

/* Bytes read (> 0), 0 the peer's close (with or without close_notify),
 * TLS_AGAIN (no whole record yet: mbedTLS keeps its part), or -1. */
int tls_read(tls_session* t, char* b, size_t n, bool* wants_write);

/* Bytes written (> 0, maybe fewer than n), TLS_AGAIN (asked again with
 * the same bytes), or -1. */
int tls_write(tls_session* t, const char* b, size_t n, bool* wants_write);

/* Decrypted bytes held (poll on the socket does not see them). */
bool tls_has_pending(tls_session* t);

/* The session's close_notify (best effort: never waits) and its
 * memory; the socket is the caller's. */
void tls_end(tls_session* t);

/* mbedTLS one call at a time (PSA is global; the dev box's 4.x has no
 * MBEDTLS_THREADING_C). Held around each mbedTLS call only (the bios
 * never wait). */
void tls_lock(void);
void tls_unlock(void);

/* Does a certificate naming san[0..san_count) (IPv4 addresses as
 * dotted text, DNS names as text) still cover every address in
 * ips[0..ip_count)? false: make a new one. No san: false. */
bool tls_san_covers(const char* const* san, size_t san_count,
                    const char* const* ips, size_t ip_count);

#endif
