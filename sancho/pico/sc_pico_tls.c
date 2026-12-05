/* SPDX-License-Identifier: GPL-2.0-or-later */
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
#include "sc_pico_build_day.h"
#include "sc_pico_log.h"
#include "sc_pico_store.h"
#include "sc_pico_usb_net.h"

#define RECORD_NAME "tls"
#define KEY_DER_MAX_BYTES 256
#define CERT_DER_MAX_BYTES 1024
#define DAY_BYTES 8
#define ADDRESS_BYTES 4
#define HEAD_BYTES (ADDRESS_BYTES + DAY_BYTES)
#define RECORD_MAX_BYTES \
  (HEAD_BYTES + 2 + KEY_DER_MAX_BYTES + 2 + CERT_DER_MAX_BYTES)
static const uint8_t SETUP_AP_ADDRESS[4] = {192, 168, 4, 1};
#define MDNS_NAME "scanner.local"
#define SUBJECT_ALT_NAMES_MDNS_AP_STATION_USB 4
#define CERTIFICATE_VALID_DAYS 820
#define APPLE_MAX_VALID_DAYS 825
_Static_assert(CERTIFICATE_VALID_DAYS <= APPLE_MAX_VALID_DAYS,
               "Safari would refuse the certificate");
#define TICKET_KEY_LIFETIME_S 86400
#define IS_NOT_A_CA 0
#define NO_PATH_LENGTH_LIMIT (-1)

static struct {
  bool is_ready;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_pk_context key;
  mbedtls_x509_crt certificate;
  mbedtls_ssl_config config;
  mbedtls_ssl_ticket_context ticket;
  uint32_t named_station_address_or_zero;
  char build_day_yyyymmdd[DAY_BYTES + 1];
} T;

static int32_t days_since_1970_from_civil(int32_t y, int32_t m, int32_t d) {
  y -= m <= 2;
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  int32_t yoe = y - era * 400;
  int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

static void civil_from_days_since_1970(int32_t z, int32_t* y, int32_t* m,
                                       int32_t* d) {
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

static int32_t build_day_since_1970(void) {
  return days_since_1970_from_civil(
    SC_BUILD_DAY / 10000, SC_BUILD_DAY / 100 % 100, SC_BUILD_DAY % 100);
}

static void format_day_yyyymmdd(int32_t days_since_1970,
                                char out[DAY_BYTES + 1]) {
  int32_t y, m, d;
  char text[32];
  civil_from_days_since_1970(days_since_1970, &y, &m, &d);
  snprintf(text, sizeof text, "%04ld%02ld%02ld", (long)y, (long)m, (long)d);
  memcpy(out, text, DAY_BYTES);
  out[DAY_BYTES] = '\0';
}

static void put_little_endian16(uint8_t* at, uint32_t value) {
  at[0] = (uint8_t)(value & 0xffu);
  at[1] = (uint8_t)(value >> 8);
}

static uint32_t get_little_endian16(const uint8_t* at) {
  return (uint32_t)at[0] | ((uint32_t)at[1] << 8);
}

static const uint8_t* der_at_end(const uint8_t* buffer, size_t capacity,
                                 size_t der_length) {
  return buffer + capacity - der_length;
}

static void make_serial_positive_without_leading_zero(uint8_t* serial) {
  serial[0] = (uint8_t)((serial[0] & 0x7f) | 0x40);
}

static int32_t make_certificate_der_at_end(uint32_t address, uint8_t* out,
                                           size_t capacity) {
  mbedtls_x509write_cert crt;
  mbedtls_x509_san_list san[SUBJECT_ALT_NAMES_MDNS_AP_STATION_USB];
  char from[DAY_BYTES + 7], to[DAY_BYTES + 7], last_day[DAY_BYTES + 1];
  snprintf(from, sizeof from, "%s000000", T.build_day_yyyymmdd);
  format_day_yyyymmdd(build_day_since_1970() + CERTIFICATE_VALID_DAYS,
                      last_day);
  snprintf(to, sizeof to, "%s000000", last_day);
  mbedtls_asn1_sequence server_auth;
  memset(&server_auth, 0, sizeof server_auth);
  server_auth.buf.tag = MBEDTLS_ASN1_OID;
  server_auth.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);
  server_auth.buf.p = (unsigned char*)MBEDTLS_OID_SERVER_AUTH;
  uint8_t station[ADDRESS_BYTES];
  uint8_t ap[ADDRESS_BYTES];
  uint8_t usb[ADDRESS_BYTES];
  uint8_t serial[16];
  memcpy(ap, SETUP_AP_ADDRESS, sizeof ap);
  memcpy(station, &address, sizeof station);
  uint32_t usb_address = sc_pico_usb_net_address_network_order();
  memcpy(usb, &usb_address, sizeof usb);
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
  san[count].node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
  san[count].node.san.unstructured_name.p = usb;
  san[count++].node.san.unstructured_name.len = sizeof usb;
  for(size_t i = 0; i < count; i++)
    san[i].next = i + 1 < count ? &san[i + 1] : NULL;
  int code = mbedtls_ctr_drbg_random(&T.drbg, serial, sizeof serial);
  make_serial_positive_without_leading_zero(serial);
  mbedtls_x509write_crt_init(&crt);
  mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&crt, &T.key);
  mbedtls_x509write_crt_set_issuer_key(&crt, &T.key);
  if(code == 0)
    code = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial);
  if(code == 0) code = mbedtls_x509write_crt_set_validity(&crt, from, to);
  if(code == 0)
    code = mbedtls_x509write_crt_set_subject_name(&crt, "CN=Scanner");
  if(code == 0)
    code = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=Scanner");
  if(code == 0) {
    code = mbedtls_x509write_crt_set_basic_constraints(&crt, IS_NOT_A_CA,
                                                       NO_PATH_LENGTH_LIMIT);
  }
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

static int32_t replace_certificate_keeping_old_on_failure(const uint8_t* der,
                                                          size_t length) {
  mbedtls_x509_crt parsed;
  mbedtls_x509_crt_init(&parsed);
  if(mbedtls_x509_crt_parse_der(&parsed, der, length) != 0) {
    mbedtls_x509_crt_free(&parsed);
    return -1;
  }
  mbedtls_x509_crt_free(&T.certificate);
  T.certificate = parsed;
  return 0;
}

static int32_t store_key_and_load_new_certificate(uint32_t address) {
  static uint8_t record[RECORD_MAX_BYTES];
  static uint8_t der[CERT_DER_MAX_BYTES];
  int key_length = mbedtls_pk_write_key_der(&T.key, der, KEY_DER_MAX_BYTES);
  if(key_length <= 0) return -1;
  size_t at = 0;
  memcpy(record, &address, 4);
  at += 4;
  memcpy(record + at, T.build_day_yyyymmdd, DAY_BYTES);
  at += DAY_BYTES;
  put_little_endian16(record + at, (uint32_t)key_length);
  at += 2;
  memcpy(record + at, der_at_end(der, KEY_DER_MAX_BYTES, (size_t)key_length),
         (size_t)key_length);
  at += (size_t)key_length;
  int32_t cert_length = make_certificate_der_at_end(address, der, sizeof der);
  if(cert_length < 0) return -1;
  put_little_endian16(record + at, (uint32_t)cert_length);
  at += 2;
  memcpy(record + at, der_at_end(der, sizeof der, (size_t)cert_length),
         (size_t)cert_length);
  const uint8_t* cert = record + at;
  at += (size_t)cert_length;
  if(replace_certificate_keeping_old_on_failure(cert, (size_t)cert_length) !=
     0) {
    return -1;
  }
  T.named_station_address_or_zero = address;
  if(sc_pico_store_write_pausing_core1(RECORD_NAME, record, at) != 0)
    sc_pico_log("tls: the certificate is not stored (flash)");
  mbedtls_platform_zeroize(record, sizeof record);
  return 0;
}

static bool does_certificate_name_address(const mbedtls_x509_crt* certificate,
                                          uint32_t address_network_order) {
  for(const mbedtls_x509_sequence* name = &certificate->subject_alt_names;
      name != NULL; name = name->next) {
    mbedtls_x509_subject_alternative_name parsed;
    if(mbedtls_x509_parse_subject_alt_name(&name->buf, &parsed) != 0) continue;
    bool is_that_address = parsed.type == MBEDTLS_X509_SAN_IP_ADDRESS &&
                           parsed.san.unstructured_name.len == ADDRESS_BYTES &&
                           memcmp(parsed.san.unstructured_name.p,
                                  &address_network_order, ADDRESS_BYTES) == 0;
    mbedtls_x509_free_subject_alt_name(&parsed);
    if(is_that_address) return true;
  }
  return false;
}

typedef enum {
  STORED_KEY_AND_BUILD_DAY_CERTIFICATE,
  STORED_KEY_ONLY,
  STORED_NONE
} stored;

static stored load_stored(void) {
  uint32_t length = 0;
  const uint8_t* record = sc_pico_store_find(RECORD_NAME, &length);
  if(record == NULL || length < HEAD_BYTES + 2) return STORED_NONE;
  uint32_t address;
  memcpy(&address, record, 4);
  uint32_t key_length = get_little_endian16(record + HEAD_BYTES);
  if(HEAD_BYTES + 2 + key_length + 2 > length) return STORED_NONE;
  const uint8_t* key = record + HEAD_BYTES + 2;
  uint32_t cert_length =
    get_little_endian16(record + HEAD_BYTES + 2 + key_length);
  if(HEAD_BYTES + 2 + key_length + 2 + cert_length > length) return STORED_NONE;
  const uint8_t* cert = record + HEAD_BYTES + 2 + key_length + 2;
  if(mbedtls_pk_parse_key(&T.key, key, key_length, NULL, 0,
                          mbedtls_ctr_drbg_random, &T.drbg) != 0) {
    return STORED_NONE;
  }
  T.named_station_address_or_zero = address;
  if(memcmp(record + 4, T.build_day_yyyymmdd, DAY_BYTES) != 0) {
    return STORED_KEY_ONLY;
  }
  if(replace_certificate_keeping_old_on_failure(cert, cert_length) != 0) {
    return STORED_KEY_ONLY;
  }
  if(does_certificate_name_address(
       &T.certificate, sc_pico_usb_net_address_network_order()) == false) {
    return STORED_KEY_ONLY;
  }
  return STORED_KEY_AND_BUILD_DAY_CERTIFICATE;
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
                              TICKET_KEY_LIFETIME_S) == 0) {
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
  format_day_yyyymmdd(build_day_since_1970(), T.build_day_yyyymmdd);
  switch(load_stored()) {
    case STORED_KEY_AND_BUILD_DAY_CERTIFICATE:
      sc_pico_log("tls: the stored certificate (from %s)",
                  T.build_day_yyyymmdd);
      break;
    case STORED_KEY_ONLY:
      sc_pico_log("tls: the stored key, a certificate from %s",
                  T.build_day_yyyymmdd);
      if(store_key_and_load_new_certificate(T.named_station_address_or_zero) !=
         0) {
        sc_pico_log("tls: no certificate: no HTTPS");
        return -1;
      }
      break;
    case STORED_NONE:
      mbedtls_pk_free(&T.key);
      mbedtls_pk_init(&T.key);
      sc_pico_log("tls: making a key and a self-signed certificate");
      if(make_key() != 0 || store_key_and_load_new_certificate(0) != 0) {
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

bool sc_pico_tls_recertify_for_station(uint32_t station_ipv4_network_order) {
  if(T.is_ready == false ||
     station_ipv4_network_order == T.named_station_address_or_zero) {
    return false;
  }
  if(store_key_and_load_new_certificate(station_ipv4_network_order) != 0) {
    sc_pico_log("tls: no certificate for the new address");
    return false;
  }
  sc_pico_log("tls: a new certificate for this address");
  return true;
}

const mbedtls_ssl_config* sc_pico_tls_config_or_null(void) {
  return T.is_ready ? &T.config : NULL;
}
