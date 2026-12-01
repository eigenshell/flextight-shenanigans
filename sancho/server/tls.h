/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FTWEBD_TLS_H
#define FTWEBD_TLS_H

#include <stdbool.h>
#include <stddef.h>

int tls_init_key_and_certificate(const char* key_and_certificate_dir);

typedef struct tls_session tls_session;

#define TLS_AGAIN (-2)
#define TLS_FIRST_BYTE_AND_HANDSHAKE_MAX_MS 10000

typedef enum {
  TLS_FIRST_WAIT,
  TLS_FIRST_TLS,
  TLS_FIRST_PLAIN,
  TLS_FIRST_GONE
} tls_first;
tls_first tls_peek_first(int fd);

tls_session* tls_start(int fd);

int tls_handshake(tls_session* t, bool* wants_write);

int tls_read(tls_session* t, char* b, size_t n, bool* wants_write);

int tls_write(tls_session* t, const char* b, size_t n,
              bool* wants_write_then_the_same_bytes_again);

bool tls_has_pending(tls_session* t);

void tls_end(tls_session* t);

/* mbedTLS one call at a time (PSA is global; the dev box's 4.x has no
 * MBEDTLS_THREADING_C). Held around each mbedTLS call only (the bios
 * never wait). */
void tls_lock(void);
void tls_unlock(void);

bool tls_san_covers(const char* const* certificate_names,
                    size_t certificate_name_count,
                    const char* const* machine_addresses,
                    size_t machine_address_count);

#endif
