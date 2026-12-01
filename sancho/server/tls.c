/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _DEFAULT_SOURCE
#include "tls.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <psa/crypto.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/psa_util.h>
#define RNG_ARGUMENTS_BEFORE_MBEDTLS_4 \
  , mbedtls_psa_get_random, MBEDTLS_PSA_RANDOM_STATE
#else
#define RNG_ARGUMENTS_BEFORE_MBEDTLS_4
#endif

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif

bool tls_san_covers(const char* const* certificate_names,
                    size_t certificate_name_count,
                    const char* const* machine_addresses,
                    size_t machine_address_count) {
  if(certificate_name_count == 0) return false;
  for(size_t i = 0; i < machine_address_count; i++) {
    bool is_named = false;
    for(size_t k = 0; k < certificate_name_count && is_named == false; k++) {
      is_named = strcmp(certificate_names[k], machine_addresses[i]) == 0;
    }
    if(is_named == false) return false;
  }
  return true;
}

#define KEY_FILE "sancho.key"
#define CERT_FILE "sancho.crt"
#define MACHINE_ADDRESSES_MAX 16
#define CERTIFICATE_NAMES_MAX 40
#define NAME_TEXT_CAPACITY_BYTES 256
#define VALID_YEARS 10
#define TLS_RECORD_TYPE_HANDSHAKE 0x16
#define SERIAL_TOP_BIT_CLEARED_FOR_POSITIVE 0x7f
#define SERIAL_NEXT_BIT_SET_FOR_NO_LEADING_ZERO_OCTET 0x40
#define IS_NOT_A_CA 0
#define NO_PATH_LENGTH_LIMIT (-1)

typedef struct {
  char text[CERTIFICATE_NAMES_MAX][NAME_TEXT_CAPACITY_BYTES];
  size_t count;
} names;

struct tls_session {
  mbedtls_ssl_context ssl;
  int fd;
};

/* mbedTLS one call at a time (the dev box's 4.x is built without
 * MBEDTLS_THREADING_C, and the config, key and PSA are shared); the bio
 * never waits on its socket, so a stalled peer holds no one */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static mbedtls_ssl_config g_conf;
static mbedtls_x509_crt g_cert;
static mbedtls_pk_context g_key;

void tls_lock(void) { pthread_mutex_lock(&g_mu); }

void tls_unlock(void) { pthread_mutex_unlock(&g_mu); }

static void add_name(names* n, const char* text) {
  for(size_t i = 0; i < n->count; i++) {
    if(strcmp(n->text[i], text) == 0) return;
  }
  if(n->count == CERTIFICATE_NAMES_MAX ||
     strlen(text) >= NAME_TEXT_CAPACITY_BYTES)
    return;
  strcpy(n->text[n->count++], text);
}

static void up_non_loopback_ipv4_addresses(names* out) {
  struct ifaddrs *all, *i;
  out->count = 0;
  if(getifaddrs(&all) != 0) return;
  for(i = all; i != NULL && out->count < MACHINE_ADDRESSES_MAX;
      i = i->ifa_next) {
    if(i->ifa_addr == NULL || i->ifa_addr->sa_family != AF_INET) continue;
    if((i->ifa_flags & IFF_UP) == 0 || (i->ifa_flags & IFF_LOOPBACK)) continue;
    const struct sockaddr_in* in = (const struct sockaddr_in*)i->ifa_addr;
    const struct in_addr* a = &in->sin_addr;
    char text[INET_ADDRSTRLEN];
    if((ntohl(a->s_addr) >> 24) == 127) continue;
    if(inet_ntop(AF_INET, a, text, sizeof text) != NULL) add_name(out, text);
  }
  freeifaddrs(all);
}

static void certificate_subject_alt_names(const mbedtls_x509_crt* crt,
                                          names* out) {
  out->count = 0;
  for(const mbedtls_x509_sequence* s = &crt->subject_alt_names;
      s != NULL && s->buf.p != NULL; s = s->next) {
    mbedtls_x509_subject_alternative_name san;
    char text[NAME_TEXT_CAPACITY_BYTES];
    if(mbedtls_x509_parse_subject_alt_name(&s->buf, &san) != 0) continue;
    const mbedtls_x509_buf* b = &san.san.unstructured_name;
    text[0] = 0;
    if(san.type == MBEDTLS_X509_SAN_IP_ADDRESS && b->len == 4) {
      inet_ntop(AF_INET, b->p, text, sizeof text);
    } else if(san.type == MBEDTLS_X509_SAN_DNS_NAME && b->len < sizeof text) {
      memcpy(text, b->p, b->len);
      text[b->len] = 0;
    }
    if(text[0]) add_name(out, text);
    mbedtls_x509_free_subject_alt_name(&san);
  }
}

static bool names_cover(const names* san, const names* ips) {
  const char* s[CERTIFICATE_NAMES_MAX];
  const char* a[CERTIFICATE_NAMES_MAX];
  for(size_t i = 0; i < san->count; i++) s[i] = san->text[i];
  for(size_t i = 0; i < ips->count; i++) a[i] = ips->text[i];
  return tls_san_covers(s, san->count, a, ips->count);
}

static int load_pair_naming_every_address(const char* key_path,
                                          const char* cert_path,
                                          const names* ips) {
  names san;
  mbedtls_x509_crt_init(&g_cert);
  mbedtls_pk_init(&g_key);
  if(mbedtls_x509_crt_parse_file(&g_cert, cert_path) == 0 &&
     mbedtls_pk_parse_keyfile(&g_key, key_path,
                              NULL RNG_ARGUMENTS_BEFORE_MBEDTLS_4) == 0 &&
     mbedtls_pk_check_pair(&g_cert.pk, &g_key RNG_ARGUMENTS_BEFORE_MBEDTLS_4) ==
       0) {
    certificate_subject_alt_names(&g_cert, &san);
    if(names_cover(&san, ips)) return 0;
  }
  mbedtls_pk_free(&g_key);
  mbedtls_x509_crt_free(&g_cert);
  return -1;
}

static int write_through_temp_file_with_mode(const char* path,
                                             const unsigned char* bytes,
                                             size_t n, mode_t mode) {
  char tmp[600];
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
  if(fd < 0) return -1;
  int rc = fchmod(fd, mode);
  while(rc == 0 && n > 0) {
    ssize_t k = write(fd, bytes, n);
    if(k < 0 && errno == EINTR) continue;
    if(k <= 0) {
      rc = -1;
      break;
    }
    bytes += k;
    n -= (size_t)k;
  }
  if(close(fd) != 0) rc = -1;
  if(rc == 0) rc = rename(tmp, path);
  if(rc != 0) unlink(tmp);
  return rc;
}

static int day_that_exists_years_later(const struct tm* t, int years) {
  return t->tm_mon == 1 && t->tm_mday == 29 && years ? 28 : t->tm_mday;
}

static void format_x509_time_years_after(const struct tm* t, int years,
                                         char out[32]) {
  int day = day_that_exists_years_later(t, years);
  snprintf(out, 32, "%04d%02d%02d%02d%02d%02d", t->tm_year + 1900 + years,
           t->tm_mon + 1, day, t->tm_hour, t->tm_min, t->tm_sec);
}

static void make_serial_positive_without_leading_zero_octet(
  unsigned char* serial) {
  serial[0] =
    (unsigned char)((serial[0] & SERIAL_TOP_BIT_CLEARED_FOR_POSITIVE) |
                    SERIAL_NEXT_BIT_SET_FOR_NO_LEADING_ZERO_OCTET);
}

static int make_key_and_self_signed_certificate(const char* key_path,
                                                const char* cert_path,
                                                const names* ips) {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  mbedtls_svc_key_id_t id;
  mbedtls_pk_context key;
  mbedtls_x509write_cert crt;
  mbedtls_x509_san_list san[MACHINE_ADDRESSES_MAX + 4];
  uint8_t ip[MACHINE_ADDRESSES_MAX + 1][4];
  names dns;
  unsigned char key_pem[1024], cert_pem[4096], serial[16];
  char host[200], local[208], from[32], to[32];
  size_t count = 0;

  inet_pton(AF_INET, "127.0.0.1", ip[0]);
  for(size_t i = 0; i < ips->count; i++) {
    inet_pton(AF_INET, ips->text[i], ip[i + 1]);
  }
  for(size_t i = 0; i <= ips->count; i++) {
    san[count].node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    san[count].node.san.unstructured_name.p = ip[i];
    san[count++].node.san.unstructured_name.len = 4;
  }
  dns.count = 0;
  add_name(&dns, "localhost");
  if(gethostname(host, sizeof host) == 0 && host[0]) {
    host[sizeof host - 1] = 0;
    add_name(&dns, host);
    size_t n = strlen(host);
    if(n < 6 || strcmp(host + n - 6, ".local") != 0) {
      snprintf(local, sizeof local, "%s.local", host);
      add_name(&dns, local);
    }
  }
  for(size_t i = 0; i < dns.count; i++) {
    san[count].node.type = MBEDTLS_X509_SAN_DNS_NAME;
    san[count].node.san.unstructured_name.p = (unsigned char*)dns.text[i];
    san[count++].node.san.unstructured_name.len = strlen(dns.text[i]);
  }
  for(size_t i = 0; i < count; i++) {
    san[i].next = i + 1 < count ? &san[i + 1] : NULL;
  }

  time_t now = time(NULL);
  struct tm t;
  gmtime_r(&now, &t);
  format_x509_time_years_after(&t, 0, from);
  format_x509_time_years_after(&t, VALID_YEARS, to);

  mbedtls_pk_init(&key);
  mbedtls_x509write_crt_init(&crt);
  psa_set_key_type(&attributes,
                   PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&attributes, 256);
  psa_set_key_usage_flags(&attributes,
                          PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
  psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  int code = -1;
  if(psa_generate_key(&attributes, &id) == PSA_SUCCESS) {
    code = mbedtls_pk_copy_from_psa(id, &key);
    psa_destroy_key(id);
  }
  if(code == 0 && psa_generate_random(serial, sizeof serial) != PSA_SUCCESS) {
    code = -1;
  }
  make_serial_positive_without_leading_zero_octet(serial);
  if(code == 0) {
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &key);
    code = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial);
  }
  if(code == 0) code = mbedtls_x509write_crt_set_validity(&crt, from, to);
  if(code == 0) {
    code = mbedtls_x509write_crt_set_subject_name(&crt, "CN=Sancho");
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_set_issuer_name(&crt, "CN=Sancho");
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_set_basic_constraints(&crt, IS_NOT_A_CA,
                                                       NO_PATH_LENGTH_LIMIT);
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_set_key_usage(
      &crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_set_subject_alternative_name(&crt, san);
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_pem(
      &crt, cert_pem, sizeof cert_pem RNG_ARGUMENTS_BEFORE_MBEDTLS_4);
  }
  if(code == 0) code = mbedtls_pk_write_key_pem(&key, key_pem, sizeof key_pem);
  /* the key first: a certificate without its key does not load */
  if(code == 0) {
    code = write_through_temp_file_with_mode(key_path, key_pem,
                                             strlen((char*)key_pem), 0600);
  }
  if(code == 0) {
    code = write_through_temp_file_with_mode(cert_path, cert_pem,
                                             strlen((char*)cert_pem), 0644);
  }
  mbedtls_platform_zeroize(key_pem, sizeof key_pem);
  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&key);
  if(code != 0) return -1;
  printf("ftwebd: a new TLS certificate %s for", cert_path);
  for(size_t i = 0; i < count; i++) {
    char text[NAME_TEXT_CAPACITY_BYTES];
    const mbedtls_x509_buf* b = &san[i].node.san.unstructured_name;
    if(san[i].node.type == MBEDTLS_X509_SAN_IP_ADDRESS) {
      inet_ntop(AF_INET, b->p, text, sizeof text);
    } else {
      snprintf(text, sizeof text, "%.*s", (int)b->len, (const char*)b->p);
    }
    printf("%s %s", i ? "," : "", text);
  }
  printf("\n");
  return 0;
}

int tls_init_key_and_certificate(const char* key_and_certificate_dir) {
  char key_path[512], cert_path[512], text[120];
  names ips;
  if(psa_crypto_init() != PSA_SUCCESS) {
    fprintf(stderr, "ftwebd: TLS: crypto init failed\n");
    return -1;
  }
  snprintf(key_path, sizeof key_path, "%s/" KEY_FILE, key_and_certificate_dir);
  snprintf(cert_path, sizeof cert_path, "%s/" CERT_FILE,
           key_and_certificate_dir);
  up_non_loopback_ipv4_addresses(&ips);
  if(load_pair_naming_every_address(key_path, cert_path, &ips) != 0 &&
     (make_key_and_self_signed_certificate(key_path, cert_path, &ips) != 0 ||
      load_pair_naming_every_address(key_path, cert_path, &ips) != 0)) {
    fprintf(stderr, "ftwebd: cannot make %s and %s\n", key_path, cert_path);
    return -1;
  }
  mbedtls_ssl_config_init(&g_conf);
  int code = mbedtls_ssl_config_defaults(&g_conf, MBEDTLS_SSL_IS_SERVER,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
#if MBEDTLS_VERSION_MAJOR < 4
  if(code == 0) {
    mbedtls_ssl_conf_rng(&g_conf, mbedtls_psa_get_random,
                         MBEDTLS_PSA_RANDOM_STATE);
  }
#endif
  if(code == 0) code = mbedtls_ssl_conf_own_cert(&g_conf, &g_cert, &g_key);
  if(code != 0) {
    mbedtls_strerror(code, text, sizeof text);
    fprintf(stderr, "ftwebd: TLS: %s\n", text);
    return -1;
  }
  return 0;
}

static int bio_send_never_waiting(void* context, const unsigned char* b,
                                  size_t n) {
  tls_session* t = context;
  ssize_t sent;
  do {
    sent = send(t->fd, b, n, SEND_FLAGS | MSG_DONTWAIT);
  } while(sent < 0 && errno == EINTR);
  if(sent >= 0) return (int)sent;
  if(errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_WRITE;
  return MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_receive_never_waiting(void* context, unsigned char* b,
                                     size_t n) {
  tls_session* t = context;
  ssize_t got;
  do {
    got = recv(t->fd, b, n, MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got >= 0) return (int)got;
  if(errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
  return MBEDTLS_ERR_NET_RECV_FAILED;
}

static bool is_peer_close_with_or_without_close_notify(int code) {
  return code == 0 ||
         code == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
         code == MBEDTLS_ERR_SSL_CONN_EOF;
}

static int as_loop_answer(int code, bool* wants_write) {
  *wants_write = code == MBEDTLS_ERR_SSL_WANT_WRITE;
  if(code == MBEDTLS_ERR_SSL_WANT_READ || code == MBEDTLS_ERR_SSL_WANT_WRITE) {
    return TLS_AGAIN;
  }
  if(is_peer_close_with_or_without_close_notify(code)) return 0;
  return -1;
}

tls_first tls_peek_first(int fd) {
  unsigned char first;
  ssize_t got;
  do {
    got = recv(fd, &first, 1, MSG_PEEK | MSG_DONTWAIT);
  } while(got < 0 && errno == EINTR);
  if(got == 1)
    return first == TLS_RECORD_TYPE_HANDSHAKE ? TLS_FIRST_TLS : TLS_FIRST_PLAIN;
  if(got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
    return TLS_FIRST_WAIT;
  return TLS_FIRST_GONE;
}

tls_session* tls_start(int fd) {
  tls_session* t = malloc(sizeof *t);
  if(t == NULL) return NULL;
  t->fd = fd;
  pthread_mutex_lock(&g_mu);
  mbedtls_ssl_init(&t->ssl);
  int code = mbedtls_ssl_setup(&t->ssl, &g_conf);
  if(code == 0) {
    mbedtls_ssl_set_bio(&t->ssl, t, bio_send_never_waiting,
                        bio_receive_never_waiting, NULL);
  }
  if(code != 0) mbedtls_ssl_free(&t->ssl);
  pthread_mutex_unlock(&g_mu);
  if(code != 0) {
    free(t);
    return NULL;
  }
  return t;
}

int tls_handshake(tls_session* t, bool* wants_write) {
  pthread_mutex_lock(&g_mu);
  int code = mbedtls_ssl_handshake(&t->ssl);
  pthread_mutex_unlock(&g_mu);
  if(code == 0) return 0;
  int answer = as_loop_answer(code, wants_write);
  return answer == TLS_AGAIN ? TLS_AGAIN : -1;
}

int tls_read(tls_session* t, char* b, size_t n, bool* wants_write) {
  pthread_mutex_lock(&g_mu);
  int got = mbedtls_ssl_read(&t->ssl, (unsigned char*)b, n);
  pthread_mutex_unlock(&g_mu);
  *wants_write = false;
  if(got > 0) return got;
  return as_loop_answer(got, wants_write);
}

int tls_write(tls_session* t, const char* b, size_t n, bool* wants_write) {
  pthread_mutex_lock(&g_mu);
  int sent = mbedtls_ssl_write(&t->ssl, (const unsigned char*)b, n);
  pthread_mutex_unlock(&g_mu);
  *wants_write = false;
  if(sent > 0) return sent;
  int answer = as_loop_answer(sent, wants_write);
  return answer == TLS_AGAIN ? TLS_AGAIN : -1;
}

bool tls_has_pending(tls_session* t) {
  pthread_mutex_lock(&g_mu);
  bool is_pending = mbedtls_ssl_get_bytes_avail(&t->ssl) > 0;
  pthread_mutex_unlock(&g_mu);
  return is_pending;
}

void tls_end(tls_session* t) {
  if(t == NULL) return;
  pthread_mutex_lock(&g_mu);
  (void)mbedtls_ssl_close_notify(&t->ssl);
  mbedtls_ssl_free(&t->ssl);
  pthread_mutex_unlock(&g_mu);
  free(t);
}
