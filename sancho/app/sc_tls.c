/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_tls.h"

#include <mbedtls/asn1.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ticket.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_platform.h"

#define RECORD_MAGIC "SCT2"
#define RECORD_MAGIC_BYTES 4
#define DAY_TEXT_BYTES 8
#define NAMES_SHA256_BYTES 32
#define LENGTH_BYTES 2
#define LENGTH_MAX 0xffffu
#define RECORD_DAY_AT RECORD_MAGIC_BYTES
#define RECORD_NAMES_SHA256_AT (RECORD_DAY_AT + DAY_TEXT_BYTES)
#define RECORD_HEAD_BYTES (RECORD_NAMES_SHA256_AT + NAMES_SHA256_BYTES)
#define KEY_DER_MAX_BYTES 256
#define RECORD_MAX_BYTES \
  (RECORD_HEAD_BYTES +   \
   LENGTH_BYTES +        \
   KEY_DER_MAX_BYTES +   \
   LENGTH_BYTES +        \
   SC_TLS_CERTIFICATE_DER_MAX)
#define OLD_PICO_ADDRESS_BYTES 4
#define OLD_PICO_DAY_BYTES 8
#define OLD_PICO_HEAD_BYTES (OLD_PICO_ADDRESS_BYTES + OLD_PICO_DAY_BYTES)
#define IPV4_BYTES 4
#define SUBJECT_ALT_NAMES_MAX (SC_TLS_DNS_NAMES_MAX + SC_TLS_IPV4_MAX)
#define APPLE_MAX_VALID_DAYS 825
#define TICKET_KEY_LIFETIME_S 86400
#define SERIAL_BYTES 16
#define SERIAL_TOP_BIT_CLEARED_FOR_POSITIVE 0x7f
#define SERIAL_NEXT_BIT_SET_FOR_NO_LEADING_ZERO_OCTET 0x40
#define IS_NOT_A_CA 0
#define NO_PATH_LENGTH_LIMIT (-1)
#define X509_TIME_TEXT_BYTES 16
#define MIDNIGHT_HHMMSS "000000"
#define CIVIL_TEXT_BYTES 32
#define IPV4_TEXT_BYTES 20
#define LOG_LINE_BYTES 1024
#define NEW_CERTIFICATE_LOG_START "a new TLS certificate for"
#define DAY_NEVER_STORED UINT32_MAX
#define RANDOM_BITS_PERSONALIZATION "scanner tls"
#define DAYS_PER_400_YEARS 146097
#define DAYS_FROM_0000_03_01_TO_1970_01_01 719468

typedef char certificate_validity_within_apples_limit
  [SC_TLS_VALID_DAYS <= APPLE_MAX_VALID_DAYS ? 1 : -1];
typedef char
  record_lengths_fit_two_bytes[KEY_DER_MAX_BYTES <= LENGTH_MAX &&
                                   SC_TLS_CERTIFICATE_DER_MAX <= LENGTH_MAX
                                 ? 1
                                 : -1];
typedef char name_counts_fit_a_byte
  [SC_TLS_DNS_NAMES_MAX <= UINT8_MAX && SC_TLS_IPV4_MAX <= UINT8_MAX ? 1 : -1];

typedef enum {
  FOUND_NO_KEY,
  FOUND_THE_RECORD,
  FOUND_AN_OLD_PICO_RECORD,
  FOUND_AN_OLD_PEM_PAIR
} found;

typedef enum {
  THE_DAY_RULE_APPLIES,
  THE_DAY_RULE_IS_LEFT_OUT_FOR_AN_OLD_CERTIFICATE
} day_rule;

typedef struct tls_state {
  bool has_contexts;
  bool is_ready;
  bool has_certificate;
  bool has_said_the_remake_failed;
  const sc_platform* platform;
  uint32_t certificate_day_since_1970;
  bool is_remade_when_the_certificate_day_changes;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context random_bits;
  mbedtls_pk_context key;
  mbedtls_x509_crt certificate;
  mbedtls_ssl_config settings;
  mbedtls_ssl_ticket_context tickets;
  uint8_t names_covered_sha256[NAMES_SHA256_BYTES];
  uint32_t record_day_since_1970;
} tls_state;

typedef struct der_parts {
  const uint8_t* key;
  size_t key_length;
  const uint8_t* certificate;
  size_t certificate_length;
} der_parts;

typedef struct names_for_the_writer {
  mbedtls_x509_san_list entries[SUBJECT_ALT_NAMES_MAX];
  char dns[SC_TLS_DNS_NAMES_MAX][SC_TLS_DNS_NAME_BYTES];
  uint8_t ipv4[SC_TLS_IPV4_MAX][IPV4_BYTES];
} names_for_the_writer;

static const int SUITES_CHACHA_FIRST_THEN_AES_GCM_FOR_BROWSERS_WITHOUT_IT[] = {
  MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
  MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, 0};

static tls_state g_tls;

static void log_line(const char* line) {
  const sc_platform* platform = g_tls.platform;
  platform->log(platform->context, line);
}

static int32_t days_since_1970_of_civil(int32_t year, int32_t month,
                                        int32_t day) {
  year -= month <= 2;
  int32_t era = (year >= 0 ? year : year - 399) / 400;
  int32_t year_of_era = year - era * 400;
  int32_t day_of_year =
    (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  int32_t day_of_era =
    year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * DAYS_PER_400_YEARS +
         day_of_era -
         DAYS_FROM_0000_03_01_TO_1970_01_01;
}

static void civil_of_days_since_1970(int32_t days, int32_t* year,
                                     int32_t* month, int32_t* day) {
  days += DAYS_FROM_0000_03_01_TO_1970_01_01;
  int32_t era =
    (days >= 0 ? days : days - (DAYS_PER_400_YEARS - 1)) / DAYS_PER_400_YEARS;
  int32_t day_of_era = days - era * DAYS_PER_400_YEARS;
  int32_t year_of_era = (day_of_era -
                         day_of_era / 1460 +
                         day_of_era / 36524 -
                         day_of_era / 146096) /
                        365;
  int32_t day_of_year =
    day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  int32_t shifted_month = (5 * day_of_year + 2) / 153;
  *day = day_of_year - (153 * shifted_month + 2) / 5 + 1;
  *month = shifted_month + (shifted_month < 10 ? 3 : -9);
  *year = year_of_era + era * 400 + (*month <= 2);
}

static int32_t as_civil_day(uint32_t days_since_1970) {
  return days_since_1970 <= INT32_MAX ? (int32_t)days_since_1970 : INT32_MAX;
}

static void write_day_text(uint32_t days_since_1970,
                           char out[DAY_TEXT_BYTES + 1]) {
  int32_t year, month, day;
  char text[CIVIL_TEXT_BYTES];
  civil_of_days_since_1970(as_civil_day(days_since_1970), &year, &month, &day);
  snprintf(text, sizeof text, "%04ld%02ld%02ld", (long)year, (long)month,
           (long)day);
  memcpy(out, text, DAY_TEXT_BYTES);
  out[DAY_TEXT_BYTES] = '\0';
}

static bool read_digits(const uint8_t* text, size_t count, int32_t* value) {
  *value = 0;
  for(size_t index = 0; index < count; index++) {
    if(text[index] < '0' || text[index] > '9') return false;
    *value = *value * 10 + (int32_t)(text[index] - '0');
  }
  return true;
}

static uint32_t read_day_text_or_never(const uint8_t* text) {
  int32_t year, month, day;
  if(read_digits(text, 4, &year) == false ||
     read_digits(text + 4, 2, &month) == false ||
     read_digits(text + 6, 2, &day) == false)
    return DAY_NEVER_STORED;
  int32_t days = days_since_1970_of_civil(year, month, day);
  return days >= 0 ? (uint32_t)days : DAY_NEVER_STORED;
}

static uint32_t little_endian16_at(const uint8_t* at) {
  return (uint32_t)at[0] | (uint32_t)at[1] << 8;
}

static void put_little_endian16(uint8_t* at, size_t value) {
  at[0] = (uint8_t)(value & 0xffu);
  at[1] = (uint8_t)(value >> 8);
}

static bool is_whole(const sc_tls_names* names) {
  if(names == NULL ||
     names->dns_count > SC_TLS_DNS_NAMES_MAX ||
     names->ipv4_count > SC_TLS_IPV4_MAX ||
     names->dns_count + names->ipv4_count == 0)
    return false;
  for(size_t index = 0; index < names->dns_count; index++) {
    const char* name = names->dns[index];
    if(name[0] == '\0' || memchr(name, '\0', SC_TLS_DNS_NAME_BYTES) == NULL)
      return false;
  }
  return true;
}

static int32_t hash_the_names(const sc_tls_names* names,
                              uint8_t sha256[NAMES_SHA256_BYTES]) {
  mbedtls_sha256_context hash;
  uint8_t counts[2] = {(uint8_t)names->dns_count, (uint8_t)names->ipv4_count};
  mbedtls_sha256_init(&hash);
  int code = mbedtls_sha256_starts(&hash, 0);
  if(code == 0) code = mbedtls_sha256_update(&hash, counts, sizeof counts);
  for(size_t index = 0; index < names->dns_count && code == 0; index++) {
    const char* name = names->dns[index];
    code = mbedtls_sha256_update(&hash, (const unsigned char*)name,
                                 strlen(name) + 1);
  }
  for(size_t index = 0; index < names->ipv4_count && code == 0; index++) {
    uint8_t address[IPV4_BYTES];
    memcpy(address, &names->ipv4_network_order[index], sizeof address);
    code = mbedtls_sha256_update(&hash, address, sizeof address);
  }
  if(code == 0) code = mbedtls_sha256_finish(&hash, sha256);
  mbedtls_sha256_free(&hash);
  return code == 0 ? 0 : -1;
}

static void forget_the_key(void) {
  mbedtls_pk_free(&g_tls.key);
  mbedtls_pk_init(&g_tls.key);
}

static void forget_the_certificate(void) {
  mbedtls_x509_crt_free(&g_tls.certificate);
  mbedtls_x509_crt_init(&g_tls.certificate);
  g_tls.has_certificate = false;
}

static void forget_everything(void) {
  if(g_tls.has_contexts) {
    mbedtls_ssl_ticket_free(&g_tls.tickets);
    mbedtls_ssl_config_free(&g_tls.settings);
    mbedtls_x509_crt_free(&g_tls.certificate);
    mbedtls_pk_free(&g_tls.key);
    mbedtls_ctr_drbg_free(&g_tls.random_bits);
    mbedtls_entropy_free(&g_tls.entropy);
  }
  memset(&g_tls, 0, sizeof g_tls);
}

static void start_the_contexts(const sc_tls_config* config) {
  g_tls.platform = config->platform;
  g_tls.certificate_day_since_1970 = config->certificate_day_since_1970;
  g_tls.is_remade_when_the_certificate_day_changes =
    config->is_remade_when_the_certificate_day_changes;
  mbedtls_entropy_init(&g_tls.entropy);
  mbedtls_ctr_drbg_init(&g_tls.random_bits);
  mbedtls_pk_init(&g_tls.key);
  mbedtls_x509_crt_init(&g_tls.certificate);
  mbedtls_ssl_config_init(&g_tls.settings);
  mbedtls_ssl_ticket_init(&g_tls.tickets);
  g_tls.has_contexts = true;
  g_tls.record_day_since_1970 = DAY_NEVER_STORED;
}

static int32_t seed_the_random_bits(void) {
  static const char personalization[] = RANDOM_BITS_PERSONALIZATION;
  return mbedtls_ctr_drbg_seed(&g_tls.random_bits, mbedtls_entropy_func,
                               &g_tls.entropy,
                               (const unsigned char*)personalization,
                               sizeof personalization - 1) == 0
           ? 0
           : -1;
}

static bool take_the_key(const uint8_t* der_or_pem_with_its_nul,
                         size_t length) {
  forget_the_key();
  bool is_taken =
    mbedtls_pk_parse_key(&g_tls.key, der_or_pem_with_its_nul, length, NULL, 0,
                         mbedtls_ctr_drbg_random, &g_tls.random_bits) == 0 &&
    mbedtls_pk_can_do(&g_tls.key, MBEDTLS_PK_ECDSA);
  if(is_taken == false) forget_the_key();
  return is_taken;
}

static bool take_the_certificate(const uint8_t* der_or_pem_with_its_nul,
                                 size_t length) {
  forget_the_certificate();
  g_tls.has_certificate =
    mbedtls_x509_crt_parse(&g_tls.certificate, der_or_pem_with_its_nul,
                           length) == 0;
  if(g_tls.has_certificate == false) forget_the_certificate();
  return g_tls.has_certificate;
}

static bool split_the_lengths(const uint8_t* bytes, size_t length, size_t at,
                              der_parts* parts) {
  if(at > length || length - at < LENGTH_BYTES) return false;
  parts->key_length = little_endian16_at(bytes + at);
  at += LENGTH_BYTES;
  if(length - at < parts->key_length) return false;
  parts->key = bytes + at;
  at += parts->key_length;
  if(length - at < LENGTH_BYTES) return false;
  parts->certificate_length = little_endian16_at(bytes + at);
  at += LENGTH_BYTES;
  if(length - at < parts->certificate_length) return false;
  parts->certificate = bytes + at;
  return true;
}

static bool take_the_key_and_certificate_at(const uint8_t* bytes, size_t length,
                                            size_t at) {
  der_parts parts;
  if(split_the_lengths(bytes, length, at, &parts) == false ||
     take_the_key(parts.key, parts.key_length) == false)
    return false;
  take_the_certificate(parts.certificate, parts.certificate_length);
  return true;
}

static bool take_the_record(const uint8_t* bytes, size_t length) {
  if(length < RECORD_HEAD_BYTES ||
     take_the_key_and_certificate_at(bytes, length, RECORD_HEAD_BYTES) == false)
    return false;
  g_tls.record_day_since_1970 = read_day_text_or_never(bytes + RECORD_DAY_AT);
  memcpy(g_tls.names_covered_sha256, bytes + RECORD_NAMES_SHA256_AT,
         NAMES_SHA256_BYTES);
  return true;
}

static bool is_the_record(const uint8_t* bytes, size_t length) {
  return length >= RECORD_MAGIC_BYTES &&
         memcmp(bytes, RECORD_MAGIC, RECORD_MAGIC_BYTES) == 0;
}

static found take_the_stored_record(void) {
  const sc_platform* platform = g_tls.platform;
  size_t length = 0;
  const char* text = platform->borrow_record_or_null(
    platform->context, SC_TLS_RECORD_NAME, &length);
  if(text == NULL) return FOUND_NO_KEY;
  const uint8_t* bytes = (const uint8_t*)text;
  found origin = FOUND_NO_KEY;
  if(is_the_record(bytes, length)) {
    if(take_the_record(bytes, length)) origin = FOUND_THE_RECORD;
  } else if(take_the_key_and_certificate_at(bytes, length,
                                            OLD_PICO_HEAD_BYTES)) {
    origin = FOUND_AN_OLD_PICO_RECORD;
  }
  if(platform->give_back_record_or_null != NULL) {
    platform->give_back_record_or_null(platform->context, text);
  }
  if(origin == FOUND_NO_KEY) forget_the_certificate();
  return origin;
}

static uint8_t* copy_with_its_nul_or_null(const uint8_t* pem, size_t length) {
  if(pem == NULL || length == 0 || length == SIZE_MAX) return NULL;
  uint8_t* copy = malloc(length + 1);
  if(copy == NULL) return NULL;
  memcpy(copy, pem, length);
  copy[length] = '\0';
  return copy;
}

static void forget_the_copy(uint8_t* copy, size_t length) {
  if(copy == NULL) return;
  mbedtls_platform_zeroize(copy, length + 1);
  free(copy);
}

static found take_the_old_pem_pair(const sc_tls_config* config) {
  uint8_t* key = copy_with_its_nul_or_null(config->old_key_pem_or_null,
                                           config->old_key_pem_length);
  bool is_key_taken =
    key != NULL && take_the_key(key, config->old_key_pem_length + 1);
  forget_the_copy(key, config->old_key_pem_length);
  if(is_key_taken == false) return FOUND_NO_KEY;
  uint8_t* certificate = copy_with_its_nul_or_null(
    config->old_certificate_pem_or_null, config->old_certificate_pem_length);
  if(certificate != NULL)
    take_the_certificate(certificate, config->old_certificate_pem_length + 1);
  forget_the_copy(certificate, config->old_certificate_pem_length);
  return FOUND_AN_OLD_PEM_PAIR;
}

static found find_the_key_and_certificate(const sc_tls_config* config) {
  found origin = take_the_stored_record();
  if(origin == FOUND_NO_KEY) origin = take_the_old_pem_pair(config);
  return origin;
}

static bool does_the_certificate_name(int type, const uint8_t* bytes,
                                      size_t length) {
  for(const mbedtls_x509_sequence* entry = &g_tls.certificate.subject_alt_names;
      entry != NULL && entry->buf.p != NULL; entry = entry->next) {
    mbedtls_x509_subject_alternative_name name;
    if(mbedtls_x509_parse_subject_alt_name(&entry->buf, &name) != 0) continue;
    bool is_it = name.type == type &&
                 name.san.unstructured_name.len == length &&
                 memcmp(name.san.unstructured_name.p, bytes, length) == 0;
    mbedtls_x509_free_subject_alt_name(&name);
    if(is_it) return true;
  }
  return false;
}

static bool does_the_certificate_name_every_name(const sc_tls_names* names) {
  for(size_t index = 0; index < names->dns_count; index++) {
    const char* name = names->dns[index];
    if(does_the_certificate_name(MBEDTLS_X509_SAN_DNS_NAME,
                                 (const uint8_t*)name, strlen(name)) == false)
      return false;
  }
  for(size_t index = 0; index < names->ipv4_count; index++) {
    uint8_t address[IPV4_BYTES];
    memcpy(address, &names->ipv4_network_order[index], sizeof address);
    if(does_the_certificate_name(MBEDTLS_X509_SAN_IP_ADDRESS, address,
                                 sizeof address) == false)
      return false;
  }
  return true;
}

static bool does_the_certificate_match_the_key(void) {
  return g_tls.has_certificate &&
         mbedtls_pk_check_pair(&g_tls.certificate.pk, &g_tls.key,
                               mbedtls_ctr_drbg_random,
                               &g_tls.random_bits) == 0;
}

static bool is_the_certificate_near_its_expiry(void) {
  const mbedtls_x509_time* last = &g_tls.certificate.valid_to;
  int64_t last_day = days_since_1970_of_civil(last->year, last->mon, last->day);
  int64_t today = g_tls.certificate_day_since_1970;
  return last_day - today <= SC_TLS_REMAKE_DAYS_BEFORE_EXPIRY;
}

static bool has_the_certificate_day_changed(day_rule rule) {
  return rule == THE_DAY_RULE_APPLIES &&
         g_tls.is_remade_when_the_certificate_day_changes &&
         g_tls.record_day_since_1970 != g_tls.certificate_day_since_1970;
}

static bool is_the_certificate_kept_for(
  const sc_tls_names* names, const uint8_t names_sha256[NAMES_SHA256_BYTES],
  day_rule rule) {
  if(g_tls.has_certificate == false ||
     is_the_certificate_near_its_expiry() ||
     has_the_certificate_day_changed(rule))
    return false;
  if(memcmp(names_sha256, g_tls.names_covered_sha256, NAMES_SHA256_BYTES) == 0)
    return true;
  if(does_the_certificate_name_every_name(names) == false) return false;
  memcpy(g_tls.names_covered_sha256, names_sha256, NAMES_SHA256_BYTES);
  return true;
}

static int32_t make_the_key(void) {
  forget_the_key();
  if(mbedtls_pk_setup(&g_tls.key,
                      mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) != 0)
    return -1;
  return mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(g_tls.key),
                             mbedtls_ctr_drbg_random, &g_tls.random_bits) == 0
           ? 0
           : -1;
}

static int32_t move_der_to_the_start(int written, uint8_t* region,
                                     size_t capacity, size_t* length) {
  if(written <= 0 || (size_t)written > capacity) return -1;
  *length = (size_t)written;
  memmove(region, region + capacity - *length, *length);
  return 0;
}

static mbedtls_x509_san_list* list_the_names(names_for_the_writer* writer,
                                             const sc_tls_names* names) {
  size_t count = 0;
  memset(writer, 0, sizeof *writer);
  for(size_t index = 0; index < names->dns_count; index++) {
    mbedtls_x509_san_list* entry = &writer->entries[count++];
    memcpy(writer->dns[index], names->dns[index], SC_TLS_DNS_NAME_BYTES);
    entry->node.type = MBEDTLS_X509_SAN_DNS_NAME;
    entry->node.san.unstructured_name.p = (unsigned char*)writer->dns[index];
    entry->node.san.unstructured_name.len = strlen(writer->dns[index]);
  }
  for(size_t index = 0; index < names->ipv4_count; index++) {
    mbedtls_x509_san_list* entry = &writer->entries[count++];
    memcpy(writer->ipv4[index], &names->ipv4_network_order[index], IPV4_BYTES);
    entry->node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    entry->node.san.unstructured_name.p = writer->ipv4[index];
    entry->node.san.unstructured_name.len = IPV4_BYTES;
  }
  for(size_t index = 0; index + 1 < count; index++)
    writer->entries[index].next = &writer->entries[index + 1];
  return &writer->entries[0];
}

static void write_midnight_of(uint32_t days_since_1970,
                              char out[X509_TIME_TEXT_BYTES]) {
  char day[DAY_TEXT_BYTES + 1];
  write_day_text(days_since_1970, day);
  memcpy(out, day, DAY_TEXT_BYTES);
  memcpy(out + DAY_TEXT_BYTES, MIDNIGHT_HHMMSS, sizeof MIDNIGHT_HHMMSS);
}

static void make_serial_positive_without_leading_zero_octet(
  uint8_t serial[SERIAL_BYTES]) {
  serial[0] = (uint8_t)((serial[0] & SERIAL_TOP_BIT_CLEARED_FOR_POSITIVE) |
                        SERIAL_NEXT_BIT_SET_FOR_NO_LEADING_ZERO_OCTET);
}

static int write_the_certificate_fields(mbedtls_x509write_cert* writer,
                                        mbedtls_x509_san_list* names,
                                        uint32_t first_day) {
  mbedtls_asn1_sequence server_auth;
  uint8_t serial[SERIAL_BYTES];
  char from[X509_TIME_TEXT_BYTES];
  char to[X509_TIME_TEXT_BYTES];
  memset(&server_auth, 0, sizeof server_auth);
  server_auth.buf.tag = MBEDTLS_ASN1_OID;
  server_auth.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);
  server_auth.buf.p = (unsigned char*)MBEDTLS_OID_SERVER_AUTH;
  write_midnight_of(first_day, from);
  write_midnight_of(first_day + SC_TLS_VALID_DAYS, to);
  mbedtls_x509write_crt_set_version(writer, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(writer, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(writer, &g_tls.key);
  mbedtls_x509write_crt_set_issuer_key(writer, &g_tls.key);
  int code = mbedtls_ctr_drbg_random(&g_tls.random_bits, serial, sizeof serial);
  make_serial_positive_without_leading_zero_octet(serial);
  if(code == 0)
    code = mbedtls_x509write_crt_set_serial_raw(writer, serial, sizeof serial);
  if(code == 0) code = mbedtls_x509write_crt_set_validity(writer, from, to);
  if(code == 0)
    code = mbedtls_x509write_crt_set_subject_name(writer, "CN=Scanner");
  if(code == 0)
    code = mbedtls_x509write_crt_set_issuer_name(writer, "CN=Scanner");
  if(code == 0) {
    code = mbedtls_x509write_crt_set_basic_constraints(writer, IS_NOT_A_CA,
                                                       NO_PATH_LENGTH_LIMIT);
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_set_key_usage(
      writer, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
  }
  if(code == 0)
    code = mbedtls_x509write_crt_set_ext_key_usage(writer, &server_auth);
  if(code == 0)
    code = mbedtls_x509write_crt_set_subject_alternative_name(writer, names);
  return code;
}

static int32_t write_a_new_certificate(const sc_tls_names* names,
                                       uint8_t* region, size_t* length) {
  names_for_the_writer* listed = malloc(sizeof *listed);
  if(listed == NULL) return -1;
  mbedtls_x509write_cert writer;
  mbedtls_x509write_crt_init(&writer);
  int code = write_the_certificate_fields(
    &writer, list_the_names(listed, names), g_tls.certificate_day_since_1970);
  int written = -1;
  if(code == 0) {
    written =
      mbedtls_x509write_crt_der(&writer, region, SC_TLS_CERTIFICATE_DER_MAX,
                                mbedtls_ctr_drbg_random, &g_tls.random_bits);
  }
  mbedtls_x509write_crt_free(&writer);
  free(listed);
  return move_der_to_the_start(written, region, SC_TLS_CERTIFICATE_DER_MAX,
                               length);
}

static int32_t write_the_key(uint8_t* record, size_t* at) {
  uint8_t* region = record + *at + LENGTH_BYTES;
  size_t length = 0;
  int written = mbedtls_pk_write_key_der(&g_tls.key, region, KEY_DER_MAX_BYTES);
  if(move_der_to_the_start(written, region, KEY_DER_MAX_BYTES, &length) != 0)
    return -1;
  put_little_endian16(record + *at, length);
  *at += LENGTH_BYTES + length;
  return 0;
}

static void write_the_head(uint8_t* record,
                           const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  char day[DAY_TEXT_BYTES + 1];
  write_day_text(g_tls.certificate_day_since_1970, day);
  memcpy(record, RECORD_MAGIC, RECORD_MAGIC_BYTES);
  memcpy(record + RECORD_DAY_AT, day, DAY_TEXT_BYTES);
  memcpy(record + RECORD_NAMES_SHA256_AT, names_sha256, NAMES_SHA256_BYTES);
}

static int32_t take_the_new_certificate(const uint8_t* der, size_t length) {
  mbedtls_x509_crt made;
  mbedtls_x509_crt_init(&made);
  if(mbedtls_x509_crt_parse_der(&made, der, length) != 0) {
    mbedtls_x509_crt_free(&made);
    return -1;
  }
  mbedtls_x509_crt_free(&g_tls.certificate);
  g_tls.certificate = made;
  g_tls.has_certificate = true;
  return 0;
}

static void store_the_record(const uint8_t* record, size_t length,
                             const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  const sc_platform* platform = g_tls.platform;
  g_tls.record_day_since_1970 = g_tls.certificate_day_since_1970;
  memcpy(g_tls.names_covered_sha256, names_sha256, NAMES_SHA256_BYTES);
  if(platform->store_write_atomically(platform->context, SC_TLS_RECORD_NAME,
                                      (const char*)record, length) != 0)
    log_line("tls: the certificate is not stored");
}

typedef enum {
  CERTIFICATE_MADE_NEW,
  CERTIFICATE_KEPT_FROM_BEFORE
} certificate_source;

static int32_t store_the_key_and_certificate(
  certificate_source source, const sc_tls_names* names,
  const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  uint8_t* record = malloc(RECORD_MAX_BYTES);
  if(record == NULL) return -1;
  size_t at = RECORD_HEAD_BYTES;
  size_t certificate_length = 0;
  write_the_head(record, names_sha256);
  int32_t code = write_the_key(record, &at);
  uint8_t* region = record + at + LENGTH_BYTES;
  switch(source) {
    case CERTIFICATE_MADE_NEW:
      if(code == 0)
        code = write_a_new_certificate(names, region, &certificate_length);
      if(code == 0) code = take_the_new_certificate(region, certificate_length);
      break;
    case CERTIFICATE_KEPT_FROM_BEFORE:
      certificate_length = g_tls.certificate.raw.len;
      if(certificate_length > SC_TLS_CERTIFICATE_DER_MAX) code = -1;
      if(code == 0) memcpy(region, g_tls.certificate.raw.p, certificate_length);
      break;
  }
  if(code == 0) {
    put_little_endian16(record + at, certificate_length);
    at += LENGTH_BYTES + certificate_length;
    store_the_record(record, at, names_sha256);
  }
  mbedtls_platform_zeroize(record, RECORD_MAX_BYTES);
  free(record);
  return code;
}

static size_t append_name(char* line, size_t used, const char* separator,
                          const char* name) {
  if(used + 1 >= LOG_LINE_BYTES) return used;
  int written =
    snprintf(line + used, LOG_LINE_BYTES - used, "%s%s", separator, name);
  if(written < 0) return used;
  size_t next = used + (size_t)written;
  return next < LOG_LINE_BYTES ? next : LOG_LINE_BYTES - 1;
}

static void log_the_new_certificate(const sc_tls_names* names) {
  char* line = malloc(LOG_LINE_BYTES);
  if(line == NULL) {
    log_line(NEW_CERTIFICATE_LOG_START " this machine");
    return;
  }
  size_t used = append_name(line, 0, "", NEW_CERTIFICATE_LOG_START);
  const char* separator = " ";
  for(size_t index = 0; index < names->dns_count; index++) {
    used = append_name(line, used, separator, names->dns[index]);
    separator = ", ";
  }
  for(size_t index = 0; index < names->ipv4_count; index++) {
    uint8_t address[IPV4_BYTES];
    char text[IPV4_TEXT_BYTES];
    memcpy(address, &names->ipv4_network_order[index], sizeof address);
    snprintf(text, sizeof text, "%u.%u.%u.%u", (unsigned)address[0],
             (unsigned)address[1], (unsigned)address[2], (unsigned)address[3]);
    used = append_name(line, used, separator, text);
    separator = ", ";
  }
  log_line(line);
  free(line);
}

static int32_t make_and_store_a_certificate(
  const sc_tls_names* names, const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  if(store_the_key_and_certificate(CERTIFICATE_MADE_NEW, names, names_sha256) !=
     0)
    return -1;
  log_the_new_certificate(names);
  return 0;
}

static bool is_the_found_certificate_kept_for(
  const sc_tls_names* names, const uint8_t names_sha256[NAMES_SHA256_BYTES],
  day_rule rule) {
  return does_the_certificate_match_the_key() &&
         is_the_certificate_kept_for(names, names_sha256, rule);
}

static int32_t make_a_key_and_a_certificate(
  const sc_tls_names* names, const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  log_line("tls: making a key");
  if(make_the_key() != 0) return -1;
  return make_and_store_a_certificate(names, names_sha256);
}

static int32_t remake_with_the_found_key_or_a_new_one(
  const sc_tls_names* names, const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  if(make_and_store_a_certificate(names, names_sha256) == 0) return 0;
  log_line("tls: no certificate with the found key");
  return make_a_key_and_a_certificate(names, names_sha256);
}

static int32_t keep_or_remake_the_old_certificate(
  const sc_tls_names* names, const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  if(is_the_found_certificate_kept_for(
       names, names_sha256, THE_DAY_RULE_IS_LEFT_OUT_FOR_AN_OLD_CERTIFICATE) ==
     false) {
    log_line("tls: the old key, with a new certificate");
    return remake_with_the_found_key_or_a_new_one(names, names_sha256);
  }
  log_line("tls: the old key and certificate, kept in the new record");
  g_tls.record_day_since_1970 = g_tls.certificate_day_since_1970;
  if(store_the_key_and_certificate(CERTIFICATE_KEPT_FROM_BEFORE, names,
                                   names_sha256) != 0)
    log_line("tls: the certificate is not stored");
  return 0;
}

static int32_t take_or_make_the_certificate(
  found origin, const sc_tls_names* names,
  const uint8_t names_sha256[NAMES_SHA256_BYTES]) {
  switch(origin) {
    case FOUND_NO_KEY:
      return make_a_key_and_a_certificate(names, names_sha256);
    case FOUND_THE_RECORD:
      if(is_the_found_certificate_kept_for(names, names_sha256,
                                           THE_DAY_RULE_APPLIES)) {
        log_line("tls: the stored certificate");
        return 0;
      }
      return remake_with_the_found_key_or_a_new_one(names, names_sha256);
    case FOUND_AN_OLD_PICO_RECORD:
    case FOUND_AN_OLD_PEM_PAIR:
      return keep_or_remake_the_old_certificate(names, names_sha256);
  }
  return -1;
}

static int32_t configure_the_server(void) {
  mbedtls_ssl_config* settings = &g_tls.settings;
  if(mbedtls_ssl_config_defaults(settings, MBEDTLS_SSL_IS_SERVER,
                                 MBEDTLS_SSL_TRANSPORT_STREAM,
                                 MBEDTLS_SSL_PRESET_DEFAULT) != 0)
    return -1;
  mbedtls_ssl_conf_rng(settings, mbedtls_ctr_drbg_random, &g_tls.random_bits);
  mbedtls_ssl_conf_min_tls_version(settings, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_max_tls_version(settings, MBEDTLS_SSL_VERSION_TLS1_2);
  mbedtls_ssl_conf_ciphersuites(
    settings, SUITES_CHACHA_FIRST_THEN_AES_GCM_FOR_BROWSERS_WITHOUT_IT);
  if(mbedtls_ssl_conf_own_cert(settings, &g_tls.certificate, &g_tls.key) != 0)
    return -1;
  if(mbedtls_ssl_ticket_setup(&g_tls.tickets, mbedtls_ctr_drbg_random,
                              &g_tls.random_bits, MBEDTLS_CIPHER_AES_128_GCM,
                              TICKET_KEY_LIFETIME_S) == 0) {
    mbedtls_ssl_conf_session_tickets_cb(settings, mbedtls_ssl_ticket_write,
                                        mbedtls_ssl_ticket_parse,
                                        &g_tls.tickets);
  } else {
    log_line("tls: no session tickets (every connection a full handshake)");
  }
  return 0;
}

int32_t sc_tls_init(const sc_tls_config* config,
                    const sc_tls_names* names_now) {
  uint8_t names_sha256[NAMES_SHA256_BYTES];
  forget_everything();
  start_the_contexts(config);
  if(is_whole(names_now) == false ||
     hash_the_names(names_now, names_sha256) != 0) {
    log_line("tls: the names are not whole: no HTTPS");
    return -1;
  }
  if(seed_the_random_bits() != 0) {
    log_line("tls: no random numbers: no HTTPS");
    return -1;
  }
  if(psa_crypto_init() != PSA_SUCCESS) {
    log_line("tls: PSA did not start: no HTTPS");
    return -1;
  }
  found origin = find_the_key_and_certificate(config);
  if(take_or_make_the_certificate(origin, names_now, names_sha256) != 0) {
    log_line("tls: no key or certificate: no HTTPS");
    return -1;
  }
  if(configure_the_server() != 0) {
    log_line("tls: the server's settings failed: no HTTPS");
    return -1;
  }
  g_tls.is_ready = true;
  return 0;
}

void sc_tls_set_certificate_day(uint32_t day_since_1970) {
  g_tls.certificate_day_since_1970 = day_since_1970;
}

static sc_tls_recertified say_once_a_streak_that_the_old_one_stays(void) {
  if(g_tls.has_said_the_remake_failed == false)
    log_line("tls: no certificate for the new names yet: the old one stays");
  g_tls.has_said_the_remake_failed = true;
  return SC_TLS_CERTIFICATE_NOT_REMADE_YET;
}

static sc_tls_recertified end_the_streak_with(sc_tls_recertified outcome) {
  g_tls.has_said_the_remake_failed = false;
  return outcome;
}

sc_tls_recertified sc_tls_recertify_if_the_names_changed(
  const sc_tls_names* names_now) {
  uint8_t names_sha256[NAMES_SHA256_BYTES];
  if(g_tls.is_ready == false) return SC_TLS_CERTIFICATE_KEPT;
  if(is_whole(names_now) == false ||
     hash_the_names(names_now, names_sha256) != 0)
    return say_once_a_streak_that_the_old_one_stays();
  if(is_the_certificate_kept_for(names_now, names_sha256, THE_DAY_RULE_APPLIES))
    return end_the_streak_with(SC_TLS_CERTIFICATE_KEPT);
  if(make_and_store_a_certificate(names_now, names_sha256) != 0)
    return say_once_a_streak_that_the_old_one_stays();
  return end_the_streak_with(SC_TLS_CERTIFICATE_REMADE);
}

const mbedtls_ssl_config* sc_tls_ssl_config_or_null(void) {
  return g_tls.is_ready ? &g_tls.settings : NULL;
}

static int send_through_the_platform(void* context, const unsigned char* bytes,
                                     size_t n) {
  sc_tls_session* session = context;
  size_t at_most = n < (size_t)INT32_MAX ? n : (size_t)INT32_MAX;
  int32_t sent = session->bio.send(session->bio.context, bytes, at_most);
  if(sent == SC_TLS_AGAIN) return MBEDTLS_ERR_SSL_WANT_WRITE;
  if(sent == SC_TLS_PEER_CLOSED) return MBEDTLS_ERR_SSL_CONN_EOF;
  if(sent < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  return (int)sent;
}

static int receive_through_the_platform(void* context, unsigned char* bytes,
                                        size_t n) {
  sc_tls_session* session = context;
  size_t at_most = n < (size_t)INT32_MAX ? n : (size_t)INT32_MAX;
  int32_t got = sc_tls_buffers_receive_growing_at_a_records_header(
    &session->buffers, &session->ssl, &session->bio, bytes, at_most);
  if(got == SC_TLS_AGAIN) return MBEDTLS_ERR_SSL_WANT_READ;
  if(got < 0) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  return (int)got;
}

int32_t sc_tls_session_start(sc_tls_session* session, const sc_tls_bio* bio) {
  memset(session, 0, sizeof *session);
  mbedtls_ssl_init(&session->ssl);
  if(g_tls.is_ready == false || bio == NULL) return -1;
  session->bio = *bio;
  if(mbedtls_ssl_setup(&session->ssl, &g_tls.settings) != 0) {
    sc_tls_session_end(session, false);
    return -1;
  }
  mbedtls_ssl_set_bio(&session->ssl, session, send_through_the_platform,
                      receive_through_the_platform, NULL);
  sc_tls_buffers_begin_after_setup(&session->buffers, &session->ssl);
  return 0;
}

static int32_t again_or_failed(int code, bool* wants_write) {
  *wants_write = code == MBEDTLS_ERR_SSL_WANT_WRITE;
  if(code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE)
    return SC_TLS_AGAIN;
  return -1;
}

static bool is_a_peer_close_with_or_without_close_notify(int code) {
  return code == 0 ||
         code == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
         code == MBEDTLS_ERR_SSL_CONN_EOF;
}

static bool is_the_next_step_curve_work(const mbedtls_ssl_context* ssl) {
  int state = ssl->MBEDTLS_PRIVATE(state);
  return state == MBEDTLS_SSL_SERVER_KEY_EXCHANGE ||
         state == MBEDTLS_SSL_CLIENT_KEY_EXCHANGE;
}

int32_t sc_tls_session_handshake(sc_tls_session* session,
                                 bool is_curve_work_held, bool* wants_write) {
  mbedtls_ssl_context* ssl = &session->ssl;
  *wants_write = false;
  while(mbedtls_ssl_is_handshake_over(ssl) == false) {
    if(is_curve_work_held && is_the_next_step_curve_work(ssl))
      return SC_TLS_AGAIN;
    int code = mbedtls_ssl_handshake_step(ssl);
    if(code != 0) return again_or_failed(code, wants_write);
  }
  return 0;
}

int32_t sc_tls_session_read(sc_tls_session* session, char* bytes, size_t n,
                            bool* wants_write) {
  int got = mbedtls_ssl_read(&session->ssl, (unsigned char*)bytes, n);
  *wants_write = false;
  if(got > 0) return got;
  if(is_a_peer_close_with_or_without_close_notify(got)) return 0;
  return again_or_failed(got, wants_write);
}

int32_t sc_tls_session_write(sc_tls_session* session, const char* bytes,
                             size_t n, bool* wants_write) {
  *wants_write = false;
  if(sc_tls_buffers_hold_a_write(&session->buffers, &session->ssl, n) != 0)
    return SC_TLS_AGAIN;
  int sent = mbedtls_ssl_write(&session->ssl, (const unsigned char*)bytes, n);
  if(sent >= 0) return sent;
  return again_or_failed(sent, wants_write);
}

bool sc_tls_session_has_pending(const sc_tls_session* session) {
  return mbedtls_ssl_get_bytes_avail(&session->ssl) > 0;
}

void sc_tls_session_rest(sc_tls_session* session) {
  sc_tls_buffers_rest_after_all_is_read(&session->buffers, &session->ssl);
}

void sc_tls_session_end(sc_tls_session* session, bool is_graceful) {
  if(is_graceful) (void)mbedtls_ssl_close_notify(&session->ssl);
  sc_tls_buffers_end_before_the_session(&session->buffers, &session->ssl);
  mbedtls_ssl_free(&session->ssl);
  memset(session, 0, sizeof *session);
}
