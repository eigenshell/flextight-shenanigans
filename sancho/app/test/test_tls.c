/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_platform.h"
#include "sc_tls.h"
#include "test/ftest.h"

#define CERTIFICATE_DAY 20000
#define RECORD_MAGIC "SCT2"
#define RECORD_MAGIC_BYTES 4
#define RECORD_DAY_BYTES 8
#define RECORD_NAMES_SHA256_BYTES 32
#define RECORD_KEY_LENGTH_AT \
  (RECORD_MAGIC_BYTES + RECORD_DAY_BYTES + RECORD_NAMES_SHA256_BYTES)
#define OLD_RECORD_ADDRESS_BYTES 4
#define OLD_RECORD_DAY "20240101"
#define OLD_RECORD_DAY_BYTES 8
#define LENGTH_BYTES 2
#define RECORD_BYTES_MAX 4096
#define LOG_TEXT_BYTES 16384
#define PIPE_BYTES 65536
#define KEY_DER_BYTES_MAX 256
#define PEM_BYTES_MAX 4096
#define ECHO_BYTES 1024
#define HANDSHAKE_STEPS_MAX 64
#define TLS_RECORD_HEADER_BYTES 5
#define TLS_RECORD_LENGTH_AT 3
#define TLS_HANDSHAKE_RECORD 0x16
#define TLS_CHANGE_CIPHER_SPEC_RECORD 0x14
#define HANDSHAKE_HEADER_BYTES 4
#define HANDSHAKE_CLIENT_HELLO 1
#define HANDSHAKE_CERTIFICATE 11
#define CLIENT_HELLO_MINOR_VERSION_AT \
  (TLS_RECORD_HEADER_BYTES + HANDSHAKE_HEADER_BYTES + 1)
#define TLS_1_1_MINOR_VERSION 2
#define TEST_CERTIFICATE_FROM "20240101000000"
#define TEST_CERTIFICATE_TO "20340101000000"
#define TEST_SERIAL_BYTES 8
#define IPV4_BYTES 4
#define TEST_NAMES_MAX (SC_TLS_DNS_NAMES_MAX + SC_TLS_IPV4_MAX)
#define DAYS_BEFORE_THE_REMAKE_WINDOW (SC_TLS_REMAKE_DAYS_BEFORE_EXPIRY + 1)
#define NEW_CERTIFICATE_LOGGED "a new TLS certificate for "

typedef struct fake_store {
  uint8_t tls_record[RECORD_BYTES_MAX];
  size_t tls_record_length;
  bool has_tls_record;
  uint32_t writes;
  int32_t lent;
  char log[LOG_TEXT_BYTES];
} fake_store;

typedef struct byte_pipe {
  uint8_t bytes[PIPE_BYTES];
  size_t read_at;
  size_t written;
} byte_pipe;

typedef struct record_parts {
  uint8_t key[KEY_DER_BYTES_MAX];
  size_t key_length;
  uint8_t certificate[SC_TLS_CERTIFICATE_DER_MAX];
  size_t certificate_length;
} record_parts;

typedef struct test_names_writer {
  mbedtls_x509_san_list entries[TEST_NAMES_MAX];
  uint8_t ipv4[SC_TLS_IPV4_MAX][IPV4_BYTES];
} test_names_writer;

typedef struct handshake_outcome {
  bool is_client_done;
  bool is_server_done;
  bool has_client_failed;
  bool has_server_failed;
} handshake_outcome;

static fake_store g_store;
static sc_tls_config g_config;
static byte_pipe g_client_to_server;
static byte_pipe g_server_to_client;
static uint8_t g_server_sent[PIPE_BYTES];
static size_t g_server_sent_length;
static bool g_is_client_hello_turned_into_tls_1_1;
static bool g_is_the_server_send_closed_by_the_peer;
static mbedtls_entropy_context g_entropy;
static mbedtls_ctr_drbg_context g_random;

static const int AES_GCM_SUITES_WITHOUT_CHACHA[] = {
  MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
  MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, 0};

static uint32_t read_no_clock(void* context) {
  (void)context;
  return 0;
}

static int32_t fill_counting_bytes(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  for(size_t index = 0; index < n; index++) bytes[index] = (uint8_t)index;
  return 0;
}

static void keep_log_line(void* context, const char* line) {
  (void)context;
  size_t used = strlen(g_store.log);
  snprintf(g_store.log + used, sizeof g_store.log - used, "%s\n", line);
}

static int32_t write_record(void* context, const char* name, const char* bytes,
                            size_t n) {
  (void)context;
  CHECK(strcmp(name, SC_TLS_RECORD_NAME) == 0);
  CHECK(n <= sizeof g_store.tls_record);
  memcpy(g_store.tls_record, bytes, n);
  g_store.tls_record_length = n;
  g_store.has_tls_record = true;
  g_store.writes++;
  return 0;
}

static const char* borrow_an_exact_copy_an_overread_would_leave(
  void* context, const char* name, size_t* length_bytes) {
  (void)context;
  if(strcmp(name, SC_TLS_RECORD_NAME) != 0 || g_store.has_tls_record == false)
    return NULL;
  char* copy = malloc(g_store.tls_record_length);
  CHECK(copy != NULL);
  memcpy(copy, g_store.tls_record, g_store.tls_record_length);
  *length_bytes = g_store.tls_record_length;
  g_store.lent++;
  return copy;
}

static void give_back_record(void* context, const char* bytes) {
  (void)context;
  free((void*)bytes);
  g_store.lent--;
}

static const sc_platform g_platform = {
  .now_ms = read_no_clock,
  .random = fill_counting_bytes,
  .log = keep_log_line,
  .store_write_atomically = write_record,
  .borrow_record_or_null = borrow_an_exact_copy_an_overread_would_leave,
  .give_back_record_or_null = give_back_record,
};

static bool is_logged(const char* text) {
  return strstr(g_store.log, text) != NULL;
}

static void forget_the_record_and_the_log(void) {
  memset(&g_store, 0, sizeof g_store);
}

static void forget_the_log(void) { g_store.log[0] = '\0'; }

static uint32_t network_order(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  uint8_t bytes[IPV4_BYTES] = {a, b, c, d};
  uint32_t address;
  memcpy(&address, bytes, sizeof address);
  return address;
}

static void add_dns_name(sc_tls_names* names, const char* name) {
  snprintf(names->dns[names->dns_count++], SC_TLS_DNS_NAME_BYTES, "%s", name);
}

static void add_ipv4(sc_tls_names* names, uint32_t address) {
  names->ipv4_network_order[names->ipv4_count++] = address;
}

static sc_tls_names scanner_names(void) {
  sc_tls_names names;
  memset(&names, 0, sizeof names);
  add_dns_name(&names, "scanner.local");
  add_ipv4(&names, network_order(192, 0, 2, 10));
  add_ipv4(&names, network_order(198, 51, 100, 7));
  return names;
}

static sc_tls_names scanner_names_and(uint32_t address) {
  sc_tls_names names = scanner_names();
  add_ipv4(&names, address);
  return names;
}

static sc_tls_names scanner_names_without_the_last_address(void) {
  sc_tls_names names = scanner_names();
  names.ipv4_count--;
  return names;
}

static void configure_the_day(uint32_t day,
                              bool is_remade_when_the_day_changes) {
  memset(&g_config, 0, sizeof g_config);
  g_config.platform = &g_platform;
  g_config.certificate_day_since_1970 = day;
  g_config.is_remade_when_the_certificate_day_changes =
    is_remade_when_the_day_changes;
}

static uint32_t little_endian16_at(const uint8_t* at) {
  return (uint32_t)at[0] | (uint32_t)at[1] << 8;
}

static void put_little_endian16(uint8_t* at, size_t value) {
  at[0] = (uint8_t)(value & 0xffu);
  at[1] = (uint8_t)(value >> 8);
}

static record_parts parts_of_the_record(void) {
  record_parts parts;
  memset(&parts, 0, sizeof parts);
  const uint8_t* record = g_store.tls_record;
  size_t length = g_store.tls_record_length;
  CHECK(g_store.has_tls_record);
  CHECK(length >= RECORD_KEY_LENGTH_AT + LENGTH_BYTES);
  CHECK(memcmp(record, RECORD_MAGIC, RECORD_MAGIC_BYTES) == 0);
  size_t at = RECORD_KEY_LENGTH_AT;
  parts.key_length = little_endian16_at(record + at);
  at += LENGTH_BYTES;
  CHECK(parts.key_length <= sizeof parts.key);
  CHECK(at + parts.key_length + LENGTH_BYTES <= length);
  memcpy(parts.key, record + at, parts.key_length);
  at += parts.key_length;
  parts.certificate_length = little_endian16_at(record + at);
  at += LENGTH_BYTES;
  CHECK(parts.certificate_length <= sizeof parts.certificate);
  CHECK(at + parts.certificate_length == length);
  memcpy(parts.certificate, record + at, parts.certificate_length);
  return parts;
}

static int32_t days_since_1970(int32_t year, int32_t month, int32_t day) {
  year -= month <= 2;
  int32_t era = (year >= 0 ? year : year - 399) / 400;
  int32_t year_of_era = year - era * 400;
  int32_t day_of_year =
    (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  int32_t day_of_era =
    year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * 146097 + day_of_era - 719468;
}

static int32_t days_of(const mbedtls_x509_time* time) {
  return days_since_1970(time->year, time->mon, time->day);
}

static void parse_the_certificate(mbedtls_x509_crt* certificate,
                                  const record_parts* parts) {
  mbedtls_x509_crt_init(certificate);
  CHECK(mbedtls_x509_crt_parse_der(certificate, parts->certificate,
                                   parts->certificate_length) == 0);
}

static bool is_dns_name_listed(const sc_tls_names* names,
                               const mbedtls_x509_buf* value) {
  for(size_t index = 0; index < names->dns_count; index++) {
    if(strlen(names->dns[index]) == value->len &&
       memcmp(names->dns[index], value->p, value->len) == 0)
      return true;
  }
  return false;
}

static bool is_ipv4_listed(const sc_tls_names* names,
                           const mbedtls_x509_buf* value) {
  for(size_t index = 0; index < names->ipv4_count; index++) {
    if(value->len == IPV4_BYTES &&
       memcmp(&names->ipv4_network_order[index], value->p, IPV4_BYTES) == 0)
      return true;
  }
  return false;
}

static bool does_the_certificate_name_exactly(
  const mbedtls_x509_crt* certificate, const sc_tls_names* names) {
  size_t dns_seen = 0;
  size_t ipv4_seen = 0;
  bool is_each_listed = true;
  for(const mbedtls_x509_sequence* entry = &certificate->subject_alt_names;
      entry != NULL && entry->buf.p != NULL; entry = entry->next) {
    mbedtls_x509_subject_alternative_name name;
    CHECK(mbedtls_x509_parse_subject_alt_name(&entry->buf, &name) == 0);
    const mbedtls_x509_buf* value = &name.san.unstructured_name;
    if(name.type == MBEDTLS_X509_SAN_DNS_NAME) {
      is_each_listed = is_each_listed && is_dns_name_listed(names, value);
      dns_seen++;
    } else if(name.type == MBEDTLS_X509_SAN_IP_ADDRESS) {
      is_each_listed = is_each_listed && is_ipv4_listed(names, value);
      ipv4_seen++;
    } else {
      is_each_listed = false;
    }
    mbedtls_x509_free_subject_alt_name(&name);
  }
  return is_each_listed &&
         dns_seen == names->dns_count &&
         ipv4_seen == names->ipv4_count;
}

static void check_the_record_names_exactly(const sc_tls_names* names) {
  record_parts parts = parts_of_the_record();
  mbedtls_x509_crt certificate;
  parse_the_certificate(&certificate, &parts);
  CHECK(does_the_certificate_name_exactly(&certificate, names));
  mbedtls_x509_crt_free(&certificate);
}

static int32_t first_day_of_the_record_certificate(void) {
  record_parts parts = parts_of_the_record();
  mbedtls_x509_crt certificate;
  parse_the_certificate(&certificate, &parts);
  int32_t day = days_of(&certificate.valid_from);
  mbedtls_x509_crt_free(&certificate);
  return day;
}

static void make_test_key(mbedtls_pk_context* key) {
  mbedtls_pk_init(key);
  CHECK(mbedtls_pk_setup(key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) ==
        0);
  CHECK(mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(*key),
                            mbedtls_ctr_drbg_random, &g_random) == 0);
}

static size_t write_key_der(mbedtls_pk_context* key, uint8_t* out) {
  uint8_t der[KEY_DER_BYTES_MAX];
  int length = mbedtls_pk_write_key_der(key, der, sizeof der);
  CHECK(length > 0);
  memcpy(out, der + sizeof der - (size_t)length, (size_t)length);
  return (size_t)length;
}

static mbedtls_x509_san_list* list_the_names(test_names_writer* writer,
                                             const sc_tls_names* names) {
  size_t count = 0;
  for(size_t index = 0; index < names->dns_count; index++) {
    mbedtls_x509_san_list* entry = &writer->entries[count++];
    memset(entry, 0, sizeof *entry);
    entry->node.type = MBEDTLS_X509_SAN_DNS_NAME;
    entry->node.san.unstructured_name.p = (unsigned char*)names->dns[index];
    entry->node.san.unstructured_name.len = strlen(names->dns[index]);
  }
  for(size_t index = 0; index < names->ipv4_count; index++) {
    mbedtls_x509_san_list* entry = &writer->entries[count++];
    memset(entry, 0, sizeof *entry);
    memcpy(writer->ipv4[index], &names->ipv4_network_order[index], IPV4_BYTES);
    entry->node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    entry->node.san.unstructured_name.p = writer->ipv4[index];
    entry->node.san.unstructured_name.len = IPV4_BYTES;
  }
  for(size_t index = 0; index + 1 < count; index++)
    writer->entries[index].next = &writer->entries[index + 1];
  return count > 0 ? &writer->entries[0] : NULL;
}

static void start_test_certificate(mbedtls_x509write_cert* writer,
                                   test_names_writer* names_writer,
                                   mbedtls_pk_context* key,
                                   const sc_tls_names* names) {
  static const uint8_t serial[TEST_SERIAL_BYTES] = {0x41, 2, 3, 4, 5, 6, 7, 8};
  mbedtls_x509write_crt_init(writer);
  mbedtls_x509write_crt_set_version(writer, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(writer, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(writer, key);
  mbedtls_x509write_crt_set_issuer_key(writer, key);
  CHECK(mbedtls_x509write_crt_set_serial_raw(writer, (unsigned char*)serial,
                                             sizeof serial) == 0);
  CHECK(mbedtls_x509write_crt_set_validity(writer, TEST_CERTIFICATE_FROM,
                                           TEST_CERTIFICATE_TO) == 0);
  CHECK(mbedtls_x509write_crt_set_subject_name(writer, "CN=Scanner") == 0);
  CHECK(mbedtls_x509write_crt_set_issuer_name(writer, "CN=Scanner") == 0);
  CHECK(mbedtls_x509write_crt_set_subject_alternative_name(
          writer, list_the_names(names_writer, names)) == 0);
}

static size_t make_test_certificate_der(mbedtls_pk_context* key,
                                        const sc_tls_names* names,
                                        uint8_t* out) {
  mbedtls_x509write_cert writer;
  test_names_writer names_writer;
  uint8_t der[SC_TLS_CERTIFICATE_DER_MAX];
  start_test_certificate(&writer, &names_writer, key, names);
  int length = mbedtls_x509write_crt_der(&writer, der, sizeof der,
                                         mbedtls_ctr_drbg_random, &g_random);
  mbedtls_x509write_crt_free(&writer);
  CHECK(length > 0);
  memcpy(out, der + sizeof der - (size_t)length, (size_t)length);
  return (size_t)length;
}

static void make_test_certificate_pem(mbedtls_pk_context* key,
                                      const sc_tls_names* names,
                                      uint8_t out[PEM_BYTES_MAX]) {
  mbedtls_x509write_cert writer;
  test_names_writer names_writer;
  start_test_certificate(&writer, &names_writer, key, names);
  CHECK(mbedtls_x509write_crt_pem(&writer, out, PEM_BYTES_MAX,
                                  mbedtls_ctr_drbg_random, &g_random) == 0);
  mbedtls_x509write_crt_free(&writer);
}

static void make_test_key_pem(mbedtls_pk_context* key,
                              uint8_t out[PEM_BYTES_MAX]) {
  CHECK(mbedtls_pk_write_key_pem(key, out, PEM_BYTES_MAX) == 0);
}

static void give_the_old_pem_pair(const uint8_t* key_pem,
                                  const uint8_t* certificate_pem) {
  g_config.old_key_pem_or_null = key_pem;
  g_config.old_key_pem_length = strlen((const char*)key_pem);
  g_config.old_certificate_pem_or_null = certificate_pem;
  g_config.old_certificate_pem_length = strlen((const char*)certificate_pem);
}

static void store_an_old_pico_record(mbedtls_pk_context* key,
                                     const sc_tls_names* names_named) {
  uint8_t key_der[KEY_DER_BYTES_MAX];
  uint8_t certificate_der[SC_TLS_CERTIFICATE_DER_MAX];
  size_t key_length = write_key_der(key, key_der);
  size_t certificate_length =
    make_test_certificate_der(key, names_named, certificate_der);
  uint8_t* record = g_store.tls_record;
  size_t at = 0;
  memcpy(record + at, &names_named->ipv4_network_order[0],
         OLD_RECORD_ADDRESS_BYTES);
  at += OLD_RECORD_ADDRESS_BYTES;
  memcpy(record + at, OLD_RECORD_DAY, OLD_RECORD_DAY_BYTES);
  at += OLD_RECORD_DAY_BYTES;
  put_little_endian16(record + at, key_length);
  at += LENGTH_BYTES;
  memcpy(record + at, key_der, key_length);
  at += key_length;
  put_little_endian16(record + at, certificate_length);
  at += LENGTH_BYTES;
  memcpy(record + at, certificate_der, certificate_length);
  at += certificate_length;
  g_store.tls_record_length = at;
  g_store.has_tls_record = true;
}

static void push(byte_pipe* pipe, const uint8_t* bytes, size_t n) {
  CHECK(pipe->written + n <= sizeof pipe->bytes);
  memcpy(pipe->bytes + pipe->written, bytes, n);
  pipe->written += n;
}

static size_t pull(byte_pipe* pipe, uint8_t* bytes, size_t n) {
  size_t waiting = pipe->written - pipe->read_at;
  size_t taken = n < waiting ? n : waiting;
  memcpy(bytes, pipe->bytes + pipe->read_at, taken);
  pipe->read_at += taken;
  return taken;
}

static void empty_the_pipes(void) {
  memset(&g_client_to_server, 0, sizeof g_client_to_server);
  memset(&g_server_to_client, 0, sizeof g_server_to_client);
  g_server_sent_length = 0;
}

static int32_t server_send(void* context, const uint8_t* bytes, size_t n) {
  (void)context;
  if(g_is_the_server_send_closed_by_the_peer) return SC_TLS_PEER_CLOSED;
  push(&g_server_to_client, bytes, n);
  CHECK(g_server_sent_length + n <= sizeof g_server_sent);
  memcpy(g_server_sent + g_server_sent_length, bytes, n);
  g_server_sent_length += n;
  return (int32_t)n;
}

static int32_t server_receive(void* context, uint8_t* bytes, size_t n) {
  (void)context;
  size_t taken = pull(&g_client_to_server, bytes, n);
  return taken == 0 ? SC_TLS_AGAIN : (int32_t)taken;
}

static const sc_tls_bio g_server_bio = {server_send, server_receive, NULL};

static bool is_client_hello(const uint8_t* bytes, size_t n) {
  return n > CLIENT_HELLO_MINOR_VERSION_AT &&
         bytes[0] == TLS_HANDSHAKE_RECORD &&
         bytes[TLS_RECORD_HEADER_BYTES] == HANDSHAKE_CLIENT_HELLO;
}

static int client_send(void* context, const unsigned char* bytes, size_t n) {
  (void)context;
  uint8_t* sent = g_client_to_server.bytes + g_client_to_server.written;
  push(&g_client_to_server, bytes, n);
  if(g_is_client_hello_turned_into_tls_1_1 && is_client_hello(sent, n))
    sent[CLIENT_HELLO_MINOR_VERSION_AT] = TLS_1_1_MINOR_VERSION;
  return (int)n;
}

static int client_receive(void* context, unsigned char* bytes, size_t n) {
  (void)context;
  size_t taken = pull(&g_server_to_client, bytes, n);
  return taken == 0 ? MBEDTLS_ERR_SSL_WANT_READ : (int)taken;
}

static void configure_a_client_from_to(mbedtls_ssl_config* config,
                                       mbedtls_ssl_protocol_version lowest,
                                       mbedtls_ssl_protocol_version highest,
                                       const int* suites_or_null) {
  mbedtls_ssl_config_init(config);
  CHECK(mbedtls_ssl_config_defaults(config, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) == 0);
  mbedtls_ssl_conf_rng(config, mbedtls_ctr_drbg_random, &g_random);
  mbedtls_ssl_conf_authmode(config, MBEDTLS_SSL_VERIFY_NONE);
  mbedtls_ssl_conf_min_tls_version(config, lowest);
  mbedtls_ssl_conf_max_tls_version(config, highest);
  if(suites_or_null != NULL)
    mbedtls_ssl_conf_ciphersuites(config, suites_or_null);
}

static void configure_a_client(mbedtls_ssl_config* config,
                               mbedtls_ssl_protocol_version version,
                               const int* suites_or_null) {
  configure_a_client_from_to(config, version, version, suites_or_null);
}

static void start_a_client(mbedtls_ssl_context* client,
                           const mbedtls_ssl_config* config) {
  mbedtls_ssl_init(client);
  CHECK(mbedtls_ssl_setup(client, config) == 0);
  mbedtls_ssl_set_bio(client, NULL, client_send, client_receive, NULL);
}

static handshake_outcome shake_hands_holding_curve_work(
  mbedtls_ssl_context* client, sc_tls_session* server,
  bool is_curve_work_held) {
  handshake_outcome outcome;
  memset(&outcome, 0, sizeof outcome);
  for(uint32_t step = 0;
      step < HANDSHAKE_STEPS_MAX &&
      (outcome.is_client_done == false || outcome.is_server_done == false) &&
      outcome.has_client_failed == false &&
      outcome.has_server_failed == false;
      step++) {
    if(outcome.is_client_done == false) {
      int code = mbedtls_ssl_handshake(client);
      outcome.is_client_done = code == 0;
      outcome.has_client_failed = code != 0 &&
                                  code != MBEDTLS_ERR_SSL_WANT_READ &&
                                  code != MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    if(outcome.is_server_done == false) {
      bool wants_write = false;
      int32_t code =
        sc_tls_session_handshake(server, is_curve_work_held, &wants_write);
      CHECK(wants_write == false);
      outcome.is_server_done = code == 0;
      outcome.has_server_failed = code != 0 && code != SC_TLS_AGAIN;
    }
  }
  return outcome;
}

static handshake_outcome shake_hands(mbedtls_ssl_context* client,
                                     sc_tls_session* server) {
  return shake_hands_holding_curve_work(client, server, false);
}

static bool is_waiting(handshake_outcome outcome) {
  return outcome.is_client_done == false &&
         outcome.is_server_done == false &&
         outcome.has_client_failed == false &&
         outcome.has_server_failed == false;
}

static bool is_shaken(handshake_outcome outcome) {
  return outcome.is_client_done && outcome.is_server_done;
}

static void echo_one_kib(mbedtls_ssl_context* client, sc_tls_session* server) {
  uint8_t sent[ECHO_BYTES];
  uint8_t heard[ECHO_BYTES];
  char echoed[ECHO_BYTES];
  for(size_t index = 0; index < sizeof sent; index++)
    sent[index] = (uint8_t)(index * 7u + 3u);
  CHECK(mbedtls_ssl_write(client, sent, sizeof sent) == (int)sizeof sent);
  size_t got = 0;
  while(got < sizeof echoed) {
    bool wants_write = true;
    int32_t read = sc_tls_session_read(server, echoed + got,
                                       sizeof echoed - got, &wants_write);
    CHECK(read > 0);
    CHECK(wants_write == false);
    got += (size_t)read;
  }
  CHECK(sc_tls_session_has_pending(server) == false);
  bool wants_write = true;
  CHECK(sc_tls_session_write(server, echoed, sizeof echoed, &wants_write) ==
        (int32_t)sizeof echoed);
  CHECK(wants_write == false);
  size_t heard_bytes = 0;
  while(heard_bytes < sizeof heard) {
    int read =
      mbedtls_ssl_read(client, heard + heard_bytes, sizeof heard - heard_bytes);
    CHECK(read > 0);
    heard_bytes += (size_t)read;
  }
  CHECK(memcmp(sent, heard, sizeof sent) == 0);
}

static bool has_the_server_sent_its_certificate(void) {
  size_t at = 0;
  while(at + TLS_RECORD_HEADER_BYTES <= g_server_sent_length) {
    const uint8_t* record = g_server_sent + at;
    size_t length = (size_t)record[TLS_RECORD_LENGTH_AT] << 8 |
                    record[TLS_RECORD_LENGTH_AT + 1];
    if(record[0] == TLS_CHANGE_CIPHER_SPEC_RECORD) return false;
    if(record[0] == TLS_HANDSHAKE_RECORD) {
      size_t message = TLS_RECORD_HEADER_BYTES;
      while(message + HANDSHAKE_HEADER_BYTES <=
            TLS_RECORD_HEADER_BYTES + length) {
        if(record[message] == HANDSHAKE_CERTIFICATE) return true;
        size_t body = (size_t)record[message + 1] << 16 |
                      (size_t)record[message + 2] << 8 |
                      record[message + 3];
        message += HANDSHAKE_HEADER_BYTES + body;
      }
    }
    at += TLS_RECORD_HEADER_BYTES + length;
  }
  return false;
}

static void start_on_the_scanner_names(void) {
  forget_the_record_and_the_log();
  configure_the_day(CERTIFICATE_DAY, false);
  sc_tls_names names = scanner_names();
  CHECK(sc_tls_init(&g_config, &names) == 0);
}

static void test_first_start_makes_a_key_and_a_certificate_naming_every_name(
  void) {
  start_on_the_scanner_names();
  sc_tls_names names = scanner_names();
  CHECK(sc_tls_ssl_config_or_null() != NULL);
  CHECK(g_store.lent == 0);
  record_parts parts = parts_of_the_record();
  mbedtls_x509_crt certificate;
  parse_the_certificate(&certificate, &parts);
  CHECK(does_the_certificate_name_exactly(&certificate, &names));
  CHECK(mbedtls_x509_crt_check_extended_key_usage(
          &certificate, MBEDTLS_OID_SERVER_AUTH,
          MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH)) == 0);
  CHECK(mbedtls_x509_crt_check_extended_key_usage(
          &certificate, MBEDTLS_OID_CLIENT_AUTH,
          MBEDTLS_OID_SIZE(MBEDTLS_OID_CLIENT_AUTH)) != 0);
  CHECK(days_of(&certificate.valid_from) == CERTIFICATE_DAY);
  CHECK(days_of(&certificate.valid_to) == CERTIFICATE_DAY + SC_TLS_VALID_DAYS);
  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  CHECK(mbedtls_pk_parse_key(&key, parts.key, parts.key_length, NULL, 0,
                             mbedtls_ctr_drbg_random, &g_random) == 0);
  CHECK(mbedtls_pk_check_pair(&certificate.pk, &key, mbedtls_ctr_drbg_random,
                              &g_random) == 0);
  mbedtls_pk_free(&key);
  mbedtls_x509_crt_free(&certificate);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED
                  "scanner.local, 192.0.2.10, 198.51.100.7\n"));
}

static void test_same_names_keep_the_certificate(void) {
  start_on_the_scanner_names();
  record_parts before = parts_of_the_record();
  uint32_t writes = g_store.writes;
  forget_the_log();
  sc_tls_names names = scanner_names();
  CHECK(sc_tls_init(&g_config, &names) == 0);
  CHECK(sc_tls_recertify_if_the_names_changed(&names) ==
        SC_TLS_CERTIFICATE_KEPT);
  record_parts after = parts_of_the_record();
  CHECK(g_store.writes == writes);
  CHECK(memcmp(&before, &after, sizeof before) == 0);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED) == false);
  CHECK(g_store.lent == 0);
}

static void test_changed_names_remake_with_the_same_key(void) {
  start_on_the_scanner_names();
  record_parts before = parts_of_the_record();
  sc_tls_names more = scanner_names_and(network_order(203, 0, 113, 5));
  CHECK(sc_tls_recertify_if_the_names_changed(&more) ==
        SC_TLS_CERTIFICATE_REMADE);
  record_parts after = parts_of_the_record();
  CHECK(after.key_length == before.key_length);
  CHECK(memcmp(after.key, before.key, before.key_length) == 0);
  check_the_record_names_exactly(&more);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED
                  "scanner.local, 192.0.2.10, 198.51.100.7, 203.0.113.5\n"));
  uint32_t writes = g_store.writes;
  CHECK(sc_tls_recertify_if_the_names_changed(&more) ==
        SC_TLS_CERTIFICATE_KEPT);
  sc_tls_names fewer = scanner_names_without_the_last_address();
  CHECK(sc_tls_recertify_if_the_names_changed(&fewer) ==
        SC_TLS_CERTIFICATE_KEPT);
  CHECK(g_store.writes == writes);
  check_the_record_names_exactly(&more);
}

static void test_day_change_remakes_only_when_configured(void) {
  start_on_the_scanner_names();
  record_parts made = parts_of_the_record();
  sc_tls_names names = scanner_names();
  configure_the_day(CERTIFICATE_DAY + 1, false);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts kept = parts_of_the_record();
  CHECK(memcmp(&made, &kept, sizeof made) == 0);
  configure_the_day(CERTIFICATE_DAY + 1, true);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts remade = parts_of_the_record();
  CHECK(remade.certificate_length != made.certificate_length ||
        memcmp(remade.certificate, made.certificate, made.certificate_length) !=
          0);
  CHECK(memcmp(remade.key, made.key, made.key_length) == 0);
  CHECK(first_day_of_the_record_certificate() == CERTIFICATE_DAY + 1);
  uint32_t writes = g_store.writes;
  CHECK(sc_tls_init(&g_config, &names) == 0);
  CHECK(g_store.writes == writes);
}

static void test_near_expiry_remakes(void) {
  start_on_the_scanner_names();
  record_parts made = parts_of_the_record();
  sc_tls_names names = scanner_names();
  uint32_t last_day_kept =
    CERTIFICATE_DAY + SC_TLS_VALID_DAYS - DAYS_BEFORE_THE_REMAKE_WINDOW;
  configure_the_day(last_day_kept, false);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts kept = parts_of_the_record();
  CHECK(memcmp(&made, &kept, sizeof made) == 0);
  configure_the_day(last_day_kept + 1, false);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts remade = parts_of_the_record();
  CHECK(memcmp(remade.key, made.key, made.key_length) == 0);
  CHECK(first_day_of_the_record_certificate() == (int32_t)last_day_kept + 1);
}

static void test_a_day_set_after_the_start_counts_without_the_starts_config(
  void) {
  start_on_the_scanner_names();
  record_parts made = parts_of_the_record();
  memset(&g_config, 0, sizeof g_config);
  sc_tls_names names = scanner_names();
  uint32_t last_day_kept =
    CERTIFICATE_DAY + SC_TLS_VALID_DAYS - DAYS_BEFORE_THE_REMAKE_WINDOW;
  sc_tls_set_certificate_day(last_day_kept);
  CHECK(sc_tls_recertify_if_the_names_changed(&names) ==
        SC_TLS_CERTIFICATE_KEPT);
  record_parts kept = parts_of_the_record();
  CHECK(memcmp(&made, &kept, sizeof made) == 0);
  sc_tls_set_certificate_day(last_day_kept + 1);
  CHECK(sc_tls_recertify_if_the_names_changed(&names) ==
        SC_TLS_CERTIFICATE_REMADE);
  record_parts remade = parts_of_the_record();
  CHECK(memcmp(remade.key, made.key, made.key_length) == 0);
  CHECK(first_day_of_the_record_certificate() == (int32_t)last_day_kept + 1);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED));
}

static void test_old_pem_pair_naming_every_name_is_imported(void) {
  static uint8_t key_pem[PEM_BYTES_MAX];
  static uint8_t certificate_pem[PEM_BYTES_MAX];
  static uint8_t other_key_pem[PEM_BYTES_MAX];
  uint8_t key_der[KEY_DER_BYTES_MAX];
  uint8_t certificate_der[SC_TLS_CERTIFICATE_DER_MAX];
  forget_the_record_and_the_log();
  sc_tls_names names = scanner_names();
  sc_tls_names named = scanner_names_and(network_order(203, 0, 113, 9));
  mbedtls_pk_context key;
  make_test_key(&key);
  make_test_key_pem(&key, key_pem);
  make_test_certificate_pem(&key, &named, certificate_pem);
  size_t key_length = write_key_der(&key, key_der);
  mbedtls_x509_crt parsed;
  mbedtls_x509_crt_init(&parsed);
  CHECK(mbedtls_x509_crt_parse(&parsed, certificate_pem,
                               strlen((char*)certificate_pem) + 1) == 0);
  size_t certificate_length = parsed.raw.len;
  memcpy(certificate_der, parsed.raw.p, certificate_length);
  mbedtls_x509_crt_free(&parsed);
  configure_the_day(CERTIFICATE_DAY, false);
  give_the_old_pem_pair(key_pem, certificate_pem);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts parts = parts_of_the_record();
  CHECK(parts.key_length == key_length);
  CHECK(memcmp(parts.key, key_der, key_length) == 0);
  CHECK(parts.certificate_length == certificate_length);
  CHECK(memcmp(parts.certificate, certificate_der, certificate_length) == 0);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED) == false);
  CHECK(g_store.lent == 0);
  mbedtls_pk_context other_key;
  make_test_key(&other_key);
  make_test_key_pem(&other_key, other_key_pem);
  give_the_old_pem_pair(other_key_pem, certificate_pem);
  uint32_t writes = g_store.writes;
  CHECK(sc_tls_init(&g_config, &names) == 0);
  CHECK(g_store.writes == writes);
  record_parts again = parts_of_the_record();
  CHECK(memcmp(&parts, &again, sizeof parts) == 0);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED) == false);
  mbedtls_pk_free(&other_key);
  mbedtls_pk_free(&key);
}

static void test_old_pem_pair_missing_a_name_keeps_its_key_only(void) {
  static uint8_t key_pem[PEM_BYTES_MAX];
  static uint8_t certificate_pem[PEM_BYTES_MAX];
  static uint8_t other_key_pem[PEM_BYTES_MAX];
  uint8_t key_der[KEY_DER_BYTES_MAX];
  sc_tls_names names = scanner_names();
  sc_tls_names named = scanner_names_without_the_last_address();
  mbedtls_pk_context key;
  make_test_key(&key);
  make_test_key_pem(&key, key_pem);
  make_test_certificate_pem(&key, &named, certificate_pem);
  size_t key_length = write_key_der(&key, key_der);
  forget_the_record_and_the_log();
  configure_the_day(CERTIFICATE_DAY, false);
  give_the_old_pem_pair(key_pem, certificate_pem);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts parts = parts_of_the_record();
  CHECK(parts.key_length == key_length);
  CHECK(memcmp(parts.key, key_der, key_length) == 0);
  check_the_record_names_exactly(&names);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED));
  mbedtls_pk_context other_key;
  make_test_key(&other_key);
  make_test_key_pem(&other_key, other_key_pem);
  make_test_certificate_pem(&key, &names, certificate_pem);
  size_t other_key_length = write_key_der(&other_key, key_der);
  forget_the_record_and_the_log();
  give_the_old_pem_pair(other_key_pem, certificate_pem);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  parts = parts_of_the_record();
  CHECK(parts.key_length == other_key_length);
  CHECK(memcmp(parts.key, key_der, other_key_length) == 0);
  check_the_record_names_exactly(&names);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED));
  mbedtls_pk_free(&other_key);
  mbedtls_pk_free(&key);
}

static size_t copy_the_old_record_certificate(
  size_t key_length, uint8_t out[SC_TLS_CERTIFICATE_DER_MAX]) {
  size_t at =
    OLD_RECORD_ADDRESS_BYTES + OLD_RECORD_DAY_BYTES + LENGTH_BYTES + key_length;
  size_t length = little_endian16_at(g_store.tls_record + at);
  CHECK(length <= SC_TLS_CERTIFICATE_DER_MAX);
  memcpy(out, g_store.tls_record + at + LENGTH_BYTES, length);
  return length;
}

static void test_old_pico_record_is_migrated(void) {
  uint8_t key_der[KEY_DER_BYTES_MAX];
  sc_tls_names names = scanner_names();
  mbedtls_pk_context key;
  make_test_key(&key);
  size_t key_length = write_key_der(&key, key_der);
  forget_the_record_and_the_log();
  store_an_old_pico_record(&key, &names);
  uint8_t old_certificate[SC_TLS_CERTIFICATE_DER_MAX];
  size_t old_certificate_length =
    copy_the_old_record_certificate(key_length, old_certificate);
  configure_the_day(CERTIFICATE_DAY, true);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts parts = parts_of_the_record();
  CHECK(parts.key_length == key_length);
  CHECK(memcmp(parts.key, key_der, key_length) == 0);
  CHECK(parts.certificate_length == old_certificate_length);
  CHECK(memcmp(parts.certificate, old_certificate, old_certificate_length) ==
        0);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED) == false);
  uint32_t writes = g_store.writes;
  CHECK(sc_tls_init(&g_config, &names) == 0);
  CHECK(g_store.writes == writes);
  sc_tls_names fewer = scanner_names_without_the_last_address();
  forget_the_record_and_the_log();
  store_an_old_pico_record(&key, &fewer);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  parts = parts_of_the_record();
  CHECK(parts.key_length == key_length);
  CHECK(memcmp(parts.key, key_der, key_length) == 0);
  check_the_record_names_exactly(&names);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED));
  mbedtls_pk_free(&key);
}

static void test_an_old_pico_certificate_naming_the_station_outlives_the_boot(
  void) {
  uint8_t key_der[KEY_DER_BYTES_MAX];
  uint8_t old_certificate[SC_TLS_CERTIFICATE_DER_MAX];
  sc_tls_names at_boot = scanner_names();
  sc_tls_names with_the_station =
    scanner_names_and(network_order(203, 0, 113, 7));
  mbedtls_pk_context key;
  make_test_key(&key);
  size_t key_length = write_key_der(&key, key_der);
  forget_the_record_and_the_log();
  store_an_old_pico_record(&key, &with_the_station);
  size_t old_certificate_length =
    copy_the_old_record_certificate(key_length, old_certificate);
  configure_the_day(CERTIFICATE_DAY, true);
  for(uint32_t boot = 0; boot < 2; boot++) {
    CHECK(sc_tls_init(&g_config, &at_boot) == 0);
    uint32_t writes = g_store.writes;
    CHECK(sc_tls_recertify_if_the_names_changed(&with_the_station) ==
          SC_TLS_CERTIFICATE_KEPT);
    CHECK(sc_tls_recertify_if_the_names_changed(&with_the_station) ==
          SC_TLS_CERTIFICATE_KEPT);
    CHECK(g_store.writes == writes);
    record_parts parts = parts_of_the_record();
    CHECK(parts.key_length == key_length);
    CHECK(memcmp(parts.key, key_der, key_length) == 0);
    CHECK(parts.certificate_length == old_certificate_length);
    CHECK(memcmp(parts.certificate, old_certificate, old_certificate_length) ==
          0);
  }
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED) == false);
  mbedtls_pk_free(&key);
}

static void store_record_bytes(const uint8_t* bytes, size_t length) {
  forget_the_record_and_the_log();
  CHECK(length <= sizeof g_store.tls_record);
  memcpy(g_store.tls_record, bytes, length);
  g_store.tls_record_length = length;
  g_store.has_tls_record = true;
}

static void check_a_new_key_named_every_name(const sc_tls_names* names) {
  CHECK(is_logged("tls: making a key"));
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED));
  check_the_record_names_exactly(names);
  CHECK(g_store.lent == 0);
}

static void put_the_length_at(uint8_t* record, size_t at, size_t length) {
  put_little_endian16(record + at, length);
}

static void test_malformed_records_fall_back_to_the_pem_pair_or_a_new_key(
  void) {
  static uint8_t key_pem[PEM_BYTES_MAX];
  static uint8_t certificate_pem[PEM_BYTES_MAX];
  static uint8_t good[RECORD_BYTES_MAX];
  static uint8_t bad[RECORD_BYTES_MAX];
  uint8_t key_der[KEY_DER_BYTES_MAX];
  sc_tls_names names = scanner_names();
  start_on_the_scanner_names();
  size_t good_length = g_store.tls_record_length;
  memcpy(good, g_store.tls_record, good_length);
  size_t key_length = little_endian16_at(good + RECORD_KEY_LENGTH_AT);
  size_t certificate_length_at =
    RECORD_KEY_LENGTH_AT + LENGTH_BYTES + key_length;
  for(size_t index = 0; index < sizeof bad; index++)
    bad[index] = (uint8_t)(index * 31u + 7u);
  store_record_bytes(bad, sizeof bad);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  check_a_new_key_named_every_name(&names);
  store_record_bytes(good, RECORD_KEY_LENGTH_AT - 1);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  check_a_new_key_named_every_name(&names);
  memcpy(bad, good, good_length);
  put_the_length_at(bad, RECORD_KEY_LENGTH_AT, 0xffffu);
  store_record_bytes(bad, good_length);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  check_a_new_key_named_every_name(&names);
  memcpy(bad, good, good_length);
  put_the_length_at(bad, certificate_length_at, 0xffffu);
  store_record_bytes(bad, good_length);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  check_a_new_key_named_every_name(&names);
  memcpy(bad, good, good_length);
  put_the_length_at(bad, RECORD_KEY_LENGTH_AT, 0);
  store_record_bytes(bad, good_length);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  check_a_new_key_named_every_name(&names);
  mbedtls_pk_context key;
  make_test_key(&key);
  make_test_key_pem(&key, key_pem);
  make_test_certificate_pem(&key, &names, certificate_pem);
  size_t pem_key_length = write_key_der(&key, key_der);
  for(size_t index = 0; index < sizeof bad; index++)
    bad[index] = (uint8_t)(index * 31u + 7u);
  store_record_bytes(bad, sizeof bad);
  give_the_old_pem_pair(key_pem, certificate_pem);
  CHECK(sc_tls_init(&g_config, &names) == 0);
  record_parts parts = parts_of_the_record();
  CHECK(parts.key_length == pem_key_length);
  CHECK(memcmp(parts.key, key_der, pem_key_length) == 0);
  CHECK(is_logged(NEW_CERTIFICATE_LOGGED) == false);
  CHECK(g_store.lent == 0);
  mbedtls_pk_free(&key);
}

static void test_handshake_and_echo_over_tls_1_2(void) {
  start_on_the_scanner_names();
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  sc_tls_session server;
  configure_a_client(&client_config, MBEDTLS_SSL_VERSION_TLS1_2, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands(&client, &server)));
  CHECK(mbedtls_ssl_get_ciphersuite_id_from_ssl(&client) ==
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256);
  echo_one_kib(&client, &server);
  sc_tls_session_end(&server, true);
  unsigned char after_the_end[1];
  CHECK(mbedtls_ssl_read(&client, after_the_end, sizeof after_the_end) ==
        MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_config_free(&client_config);
  configure_a_client(&client_config, MBEDTLS_SSL_VERSION_TLS1_2,
                     AES_GCM_SUITES_WITHOUT_CHACHA);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands(&client, &server)));
  CHECK(mbedtls_ssl_get_ciphersuite_id_from_ssl(&client) ==
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256);
  sc_tls_session_end(&server, false);
  sc_tls_session_end(&server, false);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_config_free(&client_config);
}

static void test_a_client_offering_tls_1_2_to_1_3_gets_1_2(void) {
  start_on_the_scanner_names();
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  sc_tls_session server;
  configure_a_client_from_to(&client_config, MBEDTLS_SSL_VERSION_TLS1_2,
                             MBEDTLS_SSL_VERSION_TLS1_3, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands(&client, &server)));
  CHECK(mbedtls_ssl_get_version_number(&client) == MBEDTLS_SSL_VERSION_TLS1_2);
  CHECK(mbedtls_ssl_get_ciphersuite_id_from_ssl(&client) ==
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256);
  echo_one_kib(&client, &server);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_config_free(&client_config);
}

static void test_a_send_of_nothing_is_a_peer_close(void) {
  start_on_the_scanner_names();
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  sc_tls_session server;
  configure_a_client(&client_config, MBEDTLS_SSL_VERSION_TLS1_2, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  g_is_the_server_send_closed_by_the_peer = true;
  handshake_outcome outcome = shake_hands(&client, &server);
  g_is_the_server_send_closed_by_the_peer = false;
  CHECK(outcome.has_server_failed);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_config_free(&client_config);
}

static void refuse(mbedtls_ssl_protocol_version client_version,
                   bool is_client_hello_turned_into_tls_1_1) {
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  sc_tls_session server;
  configure_a_client(&client_config, client_version, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  g_is_client_hello_turned_into_tls_1_1 = is_client_hello_turned_into_tls_1_1;
  handshake_outcome outcome = shake_hands(&client, &server);
  g_is_client_hello_turned_into_tls_1_1 = false;
  CHECK(outcome.has_server_failed);
  CHECK(outcome.is_client_done == false);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_config_free(&client_config);
}

static void test_tls_1_3_and_tls_1_1_clients_are_refused(void) {
  start_on_the_scanner_names();
  refuse(MBEDTLS_SSL_VERSION_TLS1_3, false);
  refuse(MBEDTLS_SSL_VERSION_TLS1_2, true);
}

static void test_resumption_by_ticket(void) {
  start_on_the_scanner_names();
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  mbedtls_ssl_session saved;
  sc_tls_session server;
  configure_a_client(&client_config, MBEDTLS_SSL_VERSION_TLS1_2, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands(&client, &server)));
  CHECK(has_the_server_sent_its_certificate());
  mbedtls_ssl_session_init(&saved);
  CHECK(mbedtls_ssl_get_session(&client, &saved) == 0);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(mbedtls_ssl_set_session(&client, &saved) == 0);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands(&client, &server)));
  CHECK(has_the_server_sent_its_certificate() == false);
  echo_one_kib(&client, &server);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_session_free(&saved);
  mbedtls_ssl_config_free(&client_config);
}

static void test_a_held_full_handshake_waits_then_finishes_when_let_go(void) {
  start_on_the_scanner_names();
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  sc_tls_session server;
  configure_a_client(&client_config, MBEDTLS_SSL_VERSION_TLS1_2, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_waiting(shake_hands_holding_curve_work(&client, &server, true)));
  CHECK(is_shaken(shake_hands(&client, &server)));
  echo_one_kib(&client, &server);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_config_free(&client_config);
}

static void test_a_resumed_handshake_is_never_held(void) {
  start_on_the_scanner_names();
  mbedtls_ssl_config client_config;
  mbedtls_ssl_context client;
  mbedtls_ssl_session saved;
  sc_tls_session server;
  configure_a_client(&client_config, MBEDTLS_SSL_VERSION_TLS1_2, NULL);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands(&client, &server)));
  mbedtls_ssl_session_init(&saved);
  CHECK(mbedtls_ssl_get_session(&client, &saved) == 0);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  empty_the_pipes();
  start_a_client(&client, &client_config);
  CHECK(mbedtls_ssl_set_session(&client, &saved) == 0);
  CHECK(sc_tls_session_start(&server, &g_server_bio) == 0);
  CHECK(is_shaken(shake_hands_holding_curve_work(&client, &server, true)));
  echo_one_kib(&client, &server);
  sc_tls_session_end(&server, true);
  mbedtls_ssl_free(&client);
  mbedtls_ssl_session_free(&saved);
  mbedtls_ssl_config_free(&client_config);
}

static void seed_the_test_random_bits(void) {
  static const char personal[] = "test_tls";
  mbedtls_entropy_init(&g_entropy);
  mbedtls_ctr_drbg_init(&g_random);
  CHECK(mbedtls_ctr_drbg_seed(&g_random, mbedtls_entropy_func, &g_entropy,
                              (const unsigned char*)personal,
                              sizeof personal - 1) == 0);
}

int main(void) {
  seed_the_test_random_bits();
  test_first_start_makes_a_key_and_a_certificate_naming_every_name();
  test_same_names_keep_the_certificate();
  test_changed_names_remake_with_the_same_key();
  test_day_change_remakes_only_when_configured();
  test_near_expiry_remakes();
  test_a_day_set_after_the_start_counts_without_the_starts_config();
  test_old_pem_pair_naming_every_name_is_imported();
  test_old_pem_pair_missing_a_name_keeps_its_key_only();
  test_old_pico_record_is_migrated();
  test_an_old_pico_certificate_naming_the_station_outlives_the_boot();
  test_malformed_records_fall_back_to_the_pem_pair_or_a_new_key();
  test_handshake_and_echo_over_tls_1_2();
  test_tls_1_3_and_tls_1_1_clients_are_refused();
  test_a_client_offering_tls_1_2_to_1_3_gets_1_2();
  test_a_send_of_nothing_is_a_peer_close();
  test_resumption_by_ticket();
  test_a_held_full_handshake_waits_then_finishes_when_let_go();
  test_a_resumed_handshake_is_never_held();
  forget_the_record_and_the_log();
  mbedtls_ctr_drbg_free(&g_random);
  mbedtls_entropy_free(&g_entropy);
  return TEST_DONE();
}
