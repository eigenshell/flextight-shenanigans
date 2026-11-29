/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_tls.h. The "tls" record:
 *
 *   0   the address the certificate names besides the fixed ones (IPv4,
 *       network order; 0: none yet), 4 bytes
 *   4   the day its validity starts, "YYYYMMDD", 8 bytes
 *   12  the key's DER length, 2 bytes little-endian, then the DER
 *   .   the certificate's DER length, 2 bytes little-endian, then the DER
 *
 * Apple's browsers refuse a server certificate valid longer than 825
 * days or without serverAuth (Apple HT210176), whatever the user
 * accepts. With no clock, the validity runs from the firmware's build
 * day for VALID_DAYS; a firmware built on another day makes it again
 * (the key kept): a browser warns once after an update. */
#include "sc_pico_tls.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/entropy.h"
#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/ssl_ticket.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"
#include "sc_pico_log.h"
#include "sc_pico_store.h"
/* not used here, but rewritten for every new commit: this file then
 * compiles again, and __DATE__ (the certificate's first day) is the
 * firmware's build day */
#include "sc_version.h"

#define RECORD_NAME "tls"
/* the DER key and certificate at their longest (a P-256 key is ~121
 * bytes, the certificate ~450) */
#define KEY_DER_MAX 256
#define CERT_DER_MAX 1024
/* the record's fixed head: the address, the day */
#define DAY_BYTES 8
#define HEAD_BYTES (4 + DAY_BYTES)
/* the record at its longest: the head, two lengths, two DERs */
#define RECORD_MAX (HEAD_BYTES + 2 + KEY_DER_MAX + 2 + CERT_DER_MAX)
/* the setup AP's own address: 192.168.4.1 */
static const uint8_t AP_ADDRESS[4] = {192, 168, 4, 1};
#define MDNS_NAME "sancho.local"
/* the validity's days from the build day (Apple: 825 at most) */
#define VALID_DAYS 820
/* a session ticket's key's life (no clock: until the reboot) */
#define TICKET_LIFETIME_S 86400

static struct {
  bool is_ready;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_pk_context key;
  mbedtls_x509_crt certificate;
  mbedtls_ssl_config config;
  mbedtls_ssl_ticket_context ticket;
  /* the station's address the certificate names (0: none) */
  uint32_t address;
  /* the build day, "YYYYMMDD" (the validity's first day) */
  char day[DAY_BYTES + 1];
} T;

/* days since 1970-01-01 of a civil date (Howard Hinnant's algorithm) */
static int32_t days_from_civil(int32_t y, int32_t m, int32_t d) {
  y -= m <= 2;
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  int32_t yoe = y - era * 400;
  int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

/* the civil date of days since 1970-01-01 */
static void civil_from_days(int32_t z, int32_t* y, int32_t* m, int32_t* d) {
  z += 719468;
  int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  int32_t doe = z - era * 146097;
  int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int32_t mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp + (mp < 10 ? 3 : -9);
  *y = yoe + era * 400 + (*m <= 2);
}

/* the build day as days since 1970 (__DATE__: "Nov 29 2026") */
static int32_t build_days(void) {
  static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* date = __DATE__;
  int32_t month = 1;
  for(int32_t index = 0; index < 12; index++) {
    if(strncmp(months + 3 * index, date, 3) == 0) month = index + 1;
  }
  int32_t day = (date[4] == ' ' ? 0 : date[4] - '0') * 10 + (date[5] - '0');
  int32_t year = (date[7] - '0') * 1000 +
                 (date[8] - '0') * 100 +
                 (date[9] - '0') * 10 +
                 (date[10] - '0');
  return days_from_civil(year, month, day);
}

/* days since 1970 as "YYYYMMDD" into out (DAY_BYTES + 1) */
static void format_day(int32_t days, char* out) {
  int32_t y, m, d;
  char text[32];
  civil_from_days(days, &y, &m, &d);
  snprintf(text, sizeof text, "%04ld%02ld%02ld", (long)y, (long)m, (long)d);
  memcpy(out, text, DAY_BYTES);
  out[DAY_BYTES] = '\0';
}

static void put16(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value & 0xffu);
  at[1] = (uint8_t)(value >> 8);
}

static uint32_t get16(const uint8_t* at) {
  return (uint32_t)at[0] | ((uint32_t)at[1] << 8);
}

/* the certificate for key naming address (0: none) as DER at the end of
 * out; its length, or -1 */
static int32_t make_certificate(uint32_t address, uint8_t* out,
                                size_t capacity) {
  mbedtls_x509write_cert crt;
  mbedtls_x509_san_list san[3];
  char from[DAY_BYTES + 7], to[DAY_BYTES + 7], last_day[DAY_BYTES + 1];
  snprintf(from, sizeof from, "%s000000", T.day);
  format_day(build_days() + VALID_DAYS, last_day);
  snprintf(to, sizeof to, "%s000000", last_day);
  /* a server's key, for TLS servers only (Apple wants it said) */
  mbedtls_asn1_sequence server_auth;
  memset(&server_auth, 0, sizeof server_auth);
  server_auth.buf.tag = MBEDTLS_ASN1_OID;
  server_auth.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);
  server_auth.buf.p = (unsigned char*)MBEDTLS_OID_SERVER_AUTH;
  uint8_t station[4];
  uint8_t ap[4];
  uint8_t serial[16];
  memcpy(ap, AP_ADDRESS, sizeof ap);
  memcpy(station, &address, sizeof station);
  size_t count = 0;
  san[count].node.type = MBEDTLS_X509_SAN_DNS_NAME;
  san[count].node.san.unstructured_name.p = (unsigned char*)MDNS_NAME;
  san[count++].node.san.unstructured_name.len = strlen(MDNS_NAME);
  san[count].node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
  san[count].node.san.unstructured_name.p = ap;
  san[count++].node.san.unstructured_name.len = sizeof ap;
  if(address != 0) {
    san[count].node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    san[count].node.san.unstructured_name.p = station;
    san[count++].node.san.unstructured_name.len = sizeof station;
  }
  for(size_t i = 0; i < count; i++)
    san[i].next = i + 1 < count ? &san[i + 1] : NULL;
  int code = mbedtls_ctr_drbg_random(&T.drbg, serial, sizeof serial);
  /* positive and with no leading zero octet */
  serial[0] = (uint8_t)((serial[0] & 0x7f) | 0x40);
  mbedtls_x509write_crt_init(&crt);
  mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&crt, &T.key);
  mbedtls_x509write_crt_set_issuer_key(&crt, &T.key);
  if(code == 0)
    code = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial);
  if(code == 0) code = mbedtls_x509write_crt_set_validity(&crt, from, to);
  if(code == 0)
    code = mbedtls_x509write_crt_set_subject_name(&crt, "CN=Sancho");
  if(code == 0) code = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=Sancho");
  /* a server's own certificate, not a CA: a browser takes it after its
   * warning */
  if(code == 0) code = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
  if(code == 0) {
    code = mbedtls_x509write_crt_set_key_usage(
      &crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
  }
  if(code == 0)
    code = mbedtls_x509write_crt_set_ext_key_usage(&crt, &server_auth);
  if(code == 0)
    code = mbedtls_x509write_crt_set_subject_alternative_name(&crt, san);
  int length = -1;
  if(code == 0) {
    length = mbedtls_x509write_crt_der(&crt, out, capacity,
                                       mbedtls_ctr_drbg_random, &T.drbg);
  }
  mbedtls_x509write_crt_free(&crt);
  return length > 0 ? length : -1;
}

/* der parsed aside, then in T.certificate's place (the config points
 * at it: a failed parse leaves the old one serving). 0, or -1. */
static int32_t take_certificate(const uint8_t* der, size_t length) {
  mbedtls_x509_crt parsed;
  mbedtls_x509_crt_init(&parsed);
  if(mbedtls_x509_crt_parse_der(&parsed, der, length) != 0) {
    mbedtls_x509_crt_free(&parsed);
    return -1;
  }
  mbedtls_x509_crt_free(&T.certificate);
  /* the head moves; what it points at (its DER, its chain) is the
   * heap's, never inside the head itself */
  T.certificate = parsed;
  return 0;
}

/* The key (and a certificate naming address) into the record: 0 or -1.
 * The certificate loaded into T.certificate. */
static int32_t store_and_load(uint32_t address) {
  static uint8_t record[RECORD_MAX];
  static uint8_t der[CERT_DER_MAX];
  int key_length = mbedtls_pk_write_key_der(&T.key, der, KEY_DER_MAX);
  if(key_length <= 0) return -1;
  size_t at = 0;
  memcpy(record, &address, 4);
  at += 4;
  memcpy(record + at, T.day, DAY_BYTES);
  at += DAY_BYTES;
  put16(record + at, (uint32_t)key_length);
  at += 2;
  /* the DER sits at the end of the buffer it was written to */
  memcpy(record + at, der + KEY_DER_MAX - key_length, (size_t)key_length);
  at += (size_t)key_length;
  int32_t cert_length = make_certificate(address, der, sizeof der);
  if(cert_length < 0) return -1;
  put16(record + at, (uint32_t)cert_length);
  at += 2;
  memcpy(record + at, der + sizeof der - (size_t)cert_length,
         (size_t)cert_length);
  const uint8_t* cert = record + at;
  at += (size_t)cert_length;
  if(take_certificate(cert, (size_t)cert_length) != 0) return -1;
  T.address = address;
  if(sc_pico_store_write(RECORD_NAME, record, at) != 0)
    sc_pico_log("tls: the certificate is not stored (flash)");
  mbedtls_platform_zeroize(record, sizeof record);
  return 0;
}

/* What load_stored found. */
typedef enum {
  /* the key and a certificate of this build's day */
  STORED_WHOLE,
  /* the key; the certificate is another build's (or broken): make it
   * again */
  STORED_KEY_ONLY,
  /* nothing usable */
  STORED_NONE
} stored;

/* the stored key and certificate */
static stored load_stored(void) {
  uint32_t length = 0;
  const uint8_t* record = sc_pico_store_find(RECORD_NAME, &length);
  if(record == NULL || length < HEAD_BYTES + 2) return STORED_NONE;
  uint32_t address;
  memcpy(&address, record, 4);
  uint32_t key_length = get16(record + HEAD_BYTES);
  if(HEAD_BYTES + 2 + key_length + 2 > length) return STORED_NONE;
  const uint8_t* key = record + HEAD_BYTES + 2;
  uint32_t cert_length = get16(record + HEAD_BYTES + 2 + key_length);
  if(HEAD_BYTES + 2 + key_length + 2 + cert_length > length) return STORED_NONE;
  const uint8_t* cert = record + HEAD_BYTES + 2 + key_length + 2;
  if(mbedtls_pk_parse_key(&T.key, key, key_length, NULL, 0,
                          mbedtls_ctr_drbg_random, &T.drbg) != 0) {
    return STORED_NONE;
  }
  T.address = address;
  if(memcmp(record + 4, T.day, DAY_BYTES) != 0) return STORED_KEY_ONLY;
  if(take_certificate(cert, cert_length) != 0) return STORED_KEY_ONLY;
  return STORED_WHOLE;
}

static int32_t make_key(void) {
  mbedtls_pk_free(&T.key);
  mbedtls_pk_init(&T.key);
  if(mbedtls_pk_setup(&T.key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) !=
     0) {
    return -1;
  }
  return mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(T.key),
                             mbedtls_ctr_drbg_random, &T.drbg) == 0
           ? 0
           : -1;
}

static int32_t configure(void) {
  mbedtls_ssl_config_init(&T.config);
  if(mbedtls_ssl_config_defaults(&T.config, MBEDTLS_SSL_IS_SERVER,
                                 MBEDTLS_SSL_TRANSPORT_STREAM,
                                 MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
    return -1;
  }
  mbedtls_ssl_conf_rng(&T.config, mbedtls_ctr_drbg_random, &T.drbg);
  mbedtls_ssl_conf_min_tls_version(&T.config, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(&T.config, MBEDTLS_SSL_VERSION_TLS1_2);
  if(mbedtls_ssl_conf_own_cert(&T.config, &T.certificate, &T.key) != 0)
    return -1;
  mbedtls_ssl_ticket_init(&T.ticket);
  if(mbedtls_ssl_ticket_setup(&T.ticket, mbedtls_ctr_drbg_random, &T.drbg,
                              MBEDTLS_CIPHER_AES_128_GCM,
                              TICKET_LIFETIME_S) == 0) {
    mbedtls_ssl_conf_session_tickets_cb(&T.config, mbedtls_ssl_ticket_write,
                                        mbedtls_ssl_ticket_parse, &T.ticket);
  } else {
    sc_pico_log("tls: no session tickets (every connection a full handshake)");
  }
  return 0;
}

int32_t sc_pico_tls_init(void) {
  static const char personal[] = "sancho-tls";
  memset(&T, 0, sizeof T);
  mbedtls_entropy_init(&T.entropy);
  mbedtls_ctr_drbg_init(&T.drbg);
  mbedtls_pk_init(&T.key);
  mbedtls_x509_crt_init(&T.certificate);
  if(mbedtls_ctr_drbg_seed(&T.drbg, mbedtls_entropy_func, &T.entropy,
                           (const unsigned char*)personal,
                           sizeof personal - 1) != 0) {
    sc_pico_log("tls: no random numbers: no HTTPS");
    return -1;
  }
  if(psa_crypto_init() != PSA_SUCCESS) {
    sc_pico_log("tls: PSA did not start: no HTTPS");
    return -1;
  }
  format_day(build_days(), T.day);
  switch(load_stored()) {
    case STORED_WHOLE:
      sc_pico_log("tls: the stored certificate (from %s)", T.day);
      break;
    case STORED_KEY_ONLY:
      sc_pico_log("tls: the stored key, a certificate from %s", T.day);
      if(store_and_load(T.address) != 0) {
        sc_pico_log("tls: no certificate: no HTTPS");
        return -1;
      }
      break;
    case STORED_NONE:
      mbedtls_pk_free(&T.key);
      mbedtls_pk_init(&T.key);
      sc_pico_log("tls: making a key and a self-signed certificate");
      if(make_key() != 0 || store_and_load(0) != 0) {
        sc_pico_log("tls: no key or certificate: no HTTPS");
        return -1;
      }
      break;
  }
  if(configure() != 0) {
    sc_pico_log("tls: the server's config failed: no HTTPS");
    return -1;
  }
  T.is_ready = true;
  return 0;
}

bool sc_pico_tls_cover(uint32_t address) {
  if(T.is_ready == false || address == T.address) return false;
  /* the same key; the certificate object the config points at is
   * filled again in place */
  if(store_and_load(address) != 0) {
    sc_pico_log("tls: no certificate for the new address");
    return false;
  }
  sc_pico_log("tls: a new certificate for this address");
  return true;
}

const mbedtls_ssl_config* sc_pico_tls_config(void) {
  return T.is_ready ? &T.config : NULL;
}
