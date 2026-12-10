/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_TLS_H
#define SC_TLS_H

#include <mbedtls/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_platform.h"

#define SC_TLS_AGAIN (-2)
#define SC_TLS_PEER_CLOSED 0
#define SC_TLS_DNS_NAMES_MAX 8
#define SC_TLS_DNS_NAME_BYTES 64
#define SC_TLS_IPV4_MAX 16
#define SC_TLS_VALID_DAYS 820
#define SC_TLS_REMAKE_DAYS_BEFORE_EXPIRY 30
#define SC_TLS_CERTIFICATE_DER_MAX 2048
#define SC_TLS_RECORD_NAME "tls"

typedef struct sc_tls_names {
  char dns[SC_TLS_DNS_NAMES_MAX][SC_TLS_DNS_NAME_BYTES];
  size_t dns_count;
  uint32_t ipv4_network_order[SC_TLS_IPV4_MAX];
  size_t ipv4_count;
} sc_tls_names;

typedef struct sc_tls_config {
  const sc_platform* platform;
  uint32_t certificate_day_since_1970;
  bool is_remade_when_the_certificate_day_changes;
  const uint8_t* old_key_pem_or_null;
  size_t old_key_pem_length;
  const uint8_t* old_certificate_pem_or_null;
  size_t old_certificate_pem_length;
} sc_tls_config;

typedef enum sc_tls_recertified {
  SC_TLS_CERTIFICATE_KEPT,
  SC_TLS_CERTIFICATE_REMADE,
  SC_TLS_CERTIFICATE_NOT_REMADE_YET
} sc_tls_recertified;

int32_t sc_tls_init(const sc_tls_config* config, const sc_tls_names* names_now);

void sc_tls_set_certificate_day(uint32_t day_since_1970);

sc_tls_recertified sc_tls_recertify_if_the_names_changed(
  const sc_tls_names* names_now);

const mbedtls_ssl_config* sc_tls_ssl_config_or_null(void);

typedef struct sc_tls_bio {
  int32_t (*send)(void* context, const uint8_t* bytes, size_t n);
  int32_t (*receive)(void* context, uint8_t* bytes, size_t n);
  void* context;
} sc_tls_bio;

typedef struct sc_tls_session {
  mbedtls_ssl_context ssl;
  sc_tls_bio bio;
} sc_tls_session;

int32_t sc_tls_session_start(sc_tls_session* session, const sc_tls_bio* bio);

int32_t sc_tls_session_handshake(sc_tls_session* session,
                                 bool is_curve_work_held, bool* wants_write);

int32_t sc_tls_session_read(sc_tls_session* session, char* bytes, size_t n,
                            bool* wants_write);

int32_t sc_tls_session_write(sc_tls_session* session, const char* bytes,
                             size_t n, bool* wants_write);

bool sc_tls_session_has_pending(const sc_tls_session* session);

void sc_tls_session_end(sc_tls_session* session, bool is_graceful);

#endif
