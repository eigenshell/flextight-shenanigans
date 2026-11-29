/* SPDX-License-Identifier: GPL-2.0-or-later */
/* HTTPS on the server firmware (the Pico port, Part D, Q3): one
 * self-signed certificate, its P-256 key made from the TRNG at first
 * boot and kept in the store's "tls" record (sc_pico_store.h), with
 * the address it names. The certificate names the setup AP's address
 * (192.168.4.1), sancho.local (mDNS) and the station's address; when
 * the station comes up on another address it is made again for it (the
 * key kept), so a browser that took it once warns once more. A browser
 * takes it after its warning; the per-device name on the own domain
 * (the setup spec, Part B) replaces it later. */
#ifndef SC_PICO_TLS_H
#define SC_PICO_TLS_H

#include <stdbool.h>
#include <stdint.h>

#include "mbedtls/ssl.h"

/* Once at boot, after sc_pico_store_open: the DRBG and PSA (sc_ws's
 * SHA-1), the key and certificate (the stored ones, else new). 0, or -1
 * (no HTTPS: said why). */
int32_t sc_pico_tls_init(void);

/* The station's address (IPv4, network order) is up: the certificate
 * names it, made again when it did not. true when it changed (the
 * handshakes under way should go: they took the old one). */
bool sc_pico_tls_cover(uint32_t address);

/* The servers' shared config (NULL before a working sc_pico_tls_init). */
const mbedtls_ssl_config* sc_pico_tls_config(void);

#endif
