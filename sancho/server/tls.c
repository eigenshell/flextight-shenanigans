/* SPDX-License-Identifier: GPL-2.0-or-later */
/* tls.h. mbedTLS 3.6 (Debian trixie) and 4.x (the dev box) differ in
 * the RNG only, as in net.c: 3.x takes one where 4.x takes its
 * randomness from PSA (RNG below hands 3.x PSA's). */
#define _DEFAULT_SOURCE /* getifaddrs, gethostname, MSG_DONTWAIT */
#include "tls.h"

#include <stdio.h>
#include <string.h>

bool tls_san_covers(const char* const* san, size_t san_count,
                    const char* const* ips, size_t ip_count) {
  if(san_count == 0) return false;
  for(size_t i = 0; i < ip_count; i++) {
    bool is_named = false;
    for(size_t k = 0; k < san_count && is_named == false; k++) {
      is_named = strcmp(san[k], ips[i]) == 0;
    }
    if(is_named == false) return false;
  }
  return true;
}

#ifndef FTWEBD_TLS
int tls_init(const char* dir) {
  (void)dir;
  fprintf(stderr, "ftwebd: TLS not built in\n");
  return -1;
}

tls_open_result tls_open(http_conn* c) {
  (void)c;
  return TLS_PLAIN;
}

void tls_close(http_conn* c) { (void)c; }
#else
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
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/psa_util.h>
#define RNG , mbedtls_psa_get_random, MBEDTLS_PSA_RANDOM_STATE
#else
#define RNG
#endif

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL
#else
#define SEND_FLAGS 0
#endif

#define KEY_FILE "sancho.key"
#define CERT_FILE "sancho.crt"
/* the machine's IPv4 addresses a certificate names, at most */
#define ADDRESSES_MAX 16
/* a certificate's names read back, at most, and their longest text */
#define NAMES_MAX 40
#define NAME_TEXT_MAX 256
/* a new connection's first byte and its handshake: a peer silent this
 * long between two reads goes */
#define HANDSHAKE_MS 10000
/* close_notify on the way out: best effort, never a long wait */
#define CLOSE_NOTIFY_MS 1000
#define VALID_YEARS 10
/* a TLS record's first byte: handshake (a ClientHello) */
#define RECORD_HANDSHAKE 0x16

typedef struct {
  char text[NAMES_MAX][NAME_TEXT_MAX];
  size_t count;
} names;

typedef struct {
  mbedtls_ssl_context ssl;
  int fd;
  /* the bio's receive does not wait: a look for the peer's close
   * (tls_closed) or a read that must not wait (tls_receive_within) */
  bool is_peek;
} session;

/* mbedTLS one call at a time (the dev box's 4.x is built without
 * MBEDTLS_THREADING_C, and the config, key and PSA are shared); the bio
 * lets go while it waits on its socket, so a stalled peer holds no one */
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
  if(n->count == NAMES_MAX || strlen(text) >= NAME_TEXT_MAX) return;
  strcpy(n->text[n->count++], text);
}

/* every up, non-loopback IPv4 address of the machine, as text */
static void machine_addresses(names* out) {
  struct ifaddrs *all, *i;
  out->count = 0;
  if(getifaddrs(&all) != 0) return;
  for(i = all; i != NULL && out->count < ADDRESSES_MAX; i = i->ifa_next) {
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

/* the certificate's IP and DNS subjectAltNames, as text */
static void cert_names(const mbedtls_x509_crt* crt, names* out) {
  out->count = 0;
  for(const mbedtls_x509_sequence* s = &crt->subject_alt_names;
      s != NULL && s->buf.p != NULL; s = s->next) {
    mbedtls_x509_subject_alternative_name san;
    char text[NAME_TEXT_MAX];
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
  const char* s[NAMES_MAX];
  const char* a[NAMES_MAX];
  for(size_t i = 0; i < san->count; i++) s[i] = san->text[i];
  for(size_t i = 0; i < ips->count; i++) a[i] = ips->text[i];
  return tls_san_covers(s, san->count, a, ips->count);
}

/* g_key and g_cert from the files: 0 when they are a pair and the
 * certificate names every address in ips, else -1 (nothing kept) */
static int load(const char* key_path, const char* cert_path, const names* ips) {
  names san;
  mbedtls_x509_crt_init(&g_cert);
  mbedtls_pk_init(&g_key);
  if(mbedtls_x509_crt_parse_file(&g_cert, cert_path) == 0 &&
     mbedtls_pk_parse_keyfile(&g_key, key_path, NULL RNG) == 0 &&
     mbedtls_pk_check_pair(&g_cert.pk, &g_key RNG) == 0) {
    cert_names(&g_cert, &san);
    if(names_cover(&san, ips)) return 0;
  }
  mbedtls_pk_free(&g_key);
  mbedtls_x509_crt_free(&g_cert);
  return -1;
}

/* bytes to path through path.tmp, renamed over it, with mode */
static int write_file(const char* path, const unsigned char* bytes, size_t n,
                      mode_t mode) {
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

/* "YYYYMMDDhhmmss", years after t (29 February as the 28th) */
static void x509_time(const struct tm* t, int years, char out[32]) {
  int day = t->tm_mon == 1 && t->tm_mday == 29 && years ? 28 : t->tm_mday;
  snprintf(out, 32, "%04d%02d%02d%02d%02d%02d", t->tm_year + 1900 + years,
           t->tm_mon + 1, day, t->tm_hour, t->tm_min, t->tm_sec);
}

/* a new P-256 key and its self-signed certificate naming 127.0.0.1,
 * ips, localhost, the host name and <host>.local; 0 or -1 */
static int make(const char* key_path, const char* cert_path, const names* ips) {
  psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
  mbedtls_svc_key_id_t id;
  mbedtls_pk_context key;
  mbedtls_x509write_cert crt;
  mbedtls_x509_san_list san[ADDRESSES_MAX + 4];
  uint8_t ip[ADDRESSES_MAX + 1][4];
  names dns;
  unsigned char key_pem[1024], cert_pem[4096], serial[16];
  char host[200], local[208], from[32], to[32];
  size_t count = 0;

  /* the names: 127.0.0.1 and ips, then the DNS ones */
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
  x509_time(&t, 0, from);
  x509_time(&t, VALID_YEARS, to);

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
  /* positive and with no leading zero octet */
  if(code == 0 && psa_generate_random(serial, sizeof serial) != PSA_SUCCESS) {
    code = -1;
  }
  serial[0] = (unsigned char)((serial[0] & 0x7f) | 0x40);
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
  /* a server's own certificate, not a CA: a browser takes it after
   * its warning */
  if(code == 0) code = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
  if(code == 0) {
    code = mbedtls_x509write_crt_set_key_usage(
      &crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_set_subject_alternative_name(&crt, san);
  }
  if(code == 0) {
    code = mbedtls_x509write_crt_pem(&crt, cert_pem, sizeof cert_pem RNG);
  }
  if(code == 0) code = mbedtls_pk_write_key_pem(&key, key_pem, sizeof key_pem);
  /* the key first: a certificate without its key does not load */
  if(code == 0) {
    code = write_file(key_path, key_pem, strlen((char*)key_pem), 0600);
  }
  if(code == 0) {
    code = write_file(cert_path, cert_pem, strlen((char*)cert_pem), 0644);
  }
  mbedtls_platform_zeroize(key_pem, sizeof key_pem);
  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&key);
  if(code != 0) return -1;
  printf("ftwebd: a new TLS certificate %s for", cert_path);
  for(size_t i = 0; i < count; i++) {
    char text[NAME_TEXT_MAX];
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

int tls_init(const char* dir) {
  char key_path[512], cert_path[512], text[120];
  names ips;
  if(psa_crypto_init() != PSA_SUCCESS) {
    fprintf(stderr, "ftwebd: TLS: crypto init failed\n");
    return -1;
  }
  snprintf(key_path, sizeof key_path, "%s/" KEY_FILE, dir);
  snprintf(cert_path, sizeof cert_path, "%s/" CERT_FILE, dir);
  machine_addresses(&ips);
  if(load(key_path, cert_path, &ips) != 0 &&
     (make(key_path, cert_path, &ips) != 0 ||
      load(key_path, cert_path, &ips) != 0)) {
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

/* a blocking receive on fd gives up after ms of silence (0: never) */
static void receive_limit(int fd, unsigned ms) {
  struct timeval tv;
  tv.tv_sec = (time_t)(ms / 1000);
  tv.tv_usec = (suseconds_t)(ms % 1000 * 1000);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
}

static void send_limit(int fd, unsigned ms) {
  struct timeval tv;
  tv.tv_sec = (time_t)(ms / 1000);
  tv.tv_usec = (suseconds_t)(ms % 1000 * 1000);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

/* the bio, called with g_mu held: the socket under the records, with
 * the socket's own limits (http_sse_limits, receive_limit) */
static int bio_send(void* context, const unsigned char* b, size_t n) {
  session* t = context;
  ssize_t sent;
  pthread_mutex_unlock(&g_mu);
  do {
    sent = send(t->fd, b, n, SEND_FLAGS);
  } while(sent < 0 && errno == EINTR);
  pthread_mutex_lock(&g_mu);
  return sent < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : (int)sent;
}

static int bio_receive(void* context, unsigned char* b, size_t n) {
  session* t = context;
  ssize_t got;
  int flags = t->is_peek ? MSG_DONTWAIT : 0;
  pthread_mutex_unlock(&g_mu);
  do {
    got = recv(t->fd, b, n, flags);
  } while(got < 0 && errno == EINTR);
  int error = errno;
  pthread_mutex_lock(&g_mu);
  if(got >= 0) return (int)got;
  if(t->is_peek && (error == EAGAIN || error == EWOULDBLOCK)) {
    return MBEDTLS_ERR_SSL_WANT_READ;
  }
  return MBEDTLS_ERR_NET_RECV_FAILED;
}

static bool is_again(int code) {
  return code == MBEDTLS_ERR_SSL_WANT_READ ||
         code == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static int tls_send(http_conn* c, const char* b, size_t n) {
  session* t = c->tls;
  int sent;
  pthread_mutex_lock(&g_mu);
  do {
    sent = mbedtls_ssl_write(&t->ssl, (const unsigned char*)b, n);
  } while(is_again(sent));
  pthread_mutex_unlock(&g_mu);
  return sent > 0 ? sent : -1;
}

static int tls_receive(http_conn* c, char* b, size_t n) {
  session* t = c->tls;
  int got;
  pthread_mutex_lock(&g_mu);
  do {
    got = mbedtls_ssl_read(&t->ssl, (unsigned char*)b, n);
  } while(is_again(got));
  pthread_mutex_unlock(&g_mu);
  if(got > 0) return got;
  /* the peer's close, with or without close_notify */
  if(got == 0 ||
     got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
     got == MBEDTLS_ERR_SSL_CONN_EOF) {
    return 0;
  }
  return -1;
}

/* Only decrypted bytes count as ready: mbedTLS reads a record's exact
 * length from the socket, so a whole record never waits unseen in its
 * buffer, and poll on the socket is the truth otherwise. The read
 * itself does not wait (is_peek: the bio's MSG_DONTWAIT): a record not
 * whole yet is WANT_READ, its part kept by mbedTLS for the next call. */
static int tls_receive_within(http_conn* c, char* b, size_t n,
                              uint32_t wait_ms) {
  session* t = c->tls;
  pthread_mutex_lock(&g_mu);
  bool is_ready = mbedtls_ssl_get_bytes_avail(&t->ssl) > 0;
  pthread_mutex_unlock(&g_mu);
  if(is_ready == false) {
    struct pollfd p = {t->fd, POLLIN, 0};
    /* safe: wait_ms is a short wait (the data socket's 10 ms) */
    int ready = poll(&p, 1, (int)wait_ms);
    if(ready == 0) return HTTP_NOTHING_YET;
    if(ready < 0) return errno == EINTR ? HTTP_NOTHING_YET : -1;
  }
  pthread_mutex_lock(&g_mu);
  t->is_peek = true;
  int got = mbedtls_ssl_read(&t->ssl, (unsigned char*)b, n);
  t->is_peek = false;
  pthread_mutex_unlock(&g_mu);
  if(got > 0) return got;
  if(is_again(got)) return HTTP_NOTHING_YET;
  /* the peer's close, with or without close_notify */
  if(got == 0 ||
     got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ||
     got == MBEDTLS_ERR_SSL_CONN_EOF) {
    return 0;
  }
  return -1;
}

/* readable: a record (its close_notify, a stray byte is dropped) or
 * the socket's end */
static bool tls_closed(http_conn* c) {
  session* t = c->tls;
  struct pollfd p = {t->fd, POLLIN, 0};
  unsigned char b[256];
  if(poll(&p, 1, 0) <= 0) return false;
  pthread_mutex_lock(&g_mu);
  t->is_peek = true;
  int got = mbedtls_ssl_read(&t->ssl, b, sizeof b);
  t->is_peek = false;
  pthread_mutex_unlock(&g_mu);
  return got <= 0 && is_again(got) == false;
}

static const http_io tls_io = {tls_send, tls_receive, tls_receive_within,
                               tls_closed};

tls_open_result tls_open(http_conn* c) {
  unsigned char first;
  ssize_t got;
  receive_limit(c->s, HANDSHAKE_MS);
  do {
    got = recv(c->s, &first, 1, MSG_PEEK);
  } while(got < 0 && errno == EINTR);
  if(got != 1) return TLS_FAILED;
  /* plain http keeps the limit: it is only answered with a redirect */
  if(first != RECORD_HANDSHAKE) return TLS_PLAIN;
  session* t = malloc(sizeof *t);
  if(t == NULL) return TLS_FAILED;
  t->fd = c->s;
  t->is_peek = false;
  pthread_mutex_lock(&g_mu);
  mbedtls_ssl_init(&t->ssl);
  int code = mbedtls_ssl_setup(&t->ssl, &g_conf);
  if(code == 0) {
    mbedtls_ssl_set_bio(&t->ssl, t, bio_send, bio_receive, NULL);
    do {
      code = mbedtls_ssl_handshake(&t->ssl);
    } while(is_again(code));
  }
  if(code != 0) mbedtls_ssl_free(&t->ssl);
  pthread_mutex_unlock(&g_mu);
  if(code != 0) {
    free(t);
    return TLS_FAILED;
  }
  /* past the handshake a request waits as long as a plain one */
  receive_limit(c->s, 0);
  c->io = &tls_io;
  c->tls = t;
  return TLS_OPENED;
}

void tls_close(http_conn* c) {
  session* t = c->tls;
  if(t == NULL) return;
  send_limit(t->fd, CLOSE_NOTIFY_MS);
  pthread_mutex_lock(&g_mu);
  (void)mbedtls_ssl_close_notify(&t->ssl);
  mbedtls_ssl_free(&t->ssl);
  pthread_mutex_unlock(&g_mu);
  free(t);
  c->tls = NULL;
  c->io = &http_plain_io;
}
#endif
