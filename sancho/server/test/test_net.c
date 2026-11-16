/* SPDX-License-Identifier: GPL-2.0-or-later */
/* net.c's POSIX side: which addresses count as LAN ones, plain http
 * refused to any other before a byte goes out, and one connection to a
 * loopback listener (send, receive, a receive timeout, the peer's
 * close). TLS is covered end to end by tests/test_archive.py. */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "net.h"
#include "test/ftest.h"

static bool is_lan4(const char* text) {
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  if(inet_pton(AF_INET, text, &a.sin_addr) != 1) return false;
  return net_is_lan_address((const struct sockaddr*)&a);
}

static bool is_lan6(const char* text) {
  struct sockaddr_in6 a;
  memset(&a, 0, sizeof a);
  a.sin6_family = AF_INET6;
  if(inet_pton(AF_INET6, text, &a.sin6_addr) != 1) return false;
  return net_is_lan_address((const struct sockaddr*)&a);
}

static void test_lan_addresses(void) {
  CHECK(is_lan4("127.0.0.1") && is_lan4("127.255.0.9"));
  CHECK(is_lan4("10.0.0.1") && is_lan4("10.255.255.255"));
  CHECK(is_lan4("172.16.0.1") && is_lan4("172.31.255.1"));
  CHECK(is_lan4("172.15.0.1") == false && is_lan4("172.32.0.1") == false);
  CHECK(is_lan4("192.168.0.10") && is_lan4("192.169.0.1") == false);
  CHECK(is_lan4("169.254.3.4") && is_lan4("169.253.3.4") == false);
  CHECK(is_lan4("8.8.8.8") == false && is_lan4("100.63.255.255") == false);
  CHECK(is_lan6("::1") && is_lan6("fc00::1") && is_lan6("fdff::1"));
  CHECK(is_lan6("fe80::1") && is_lan6("febf::1"));
  CHECK(is_lan6("fec0::1") == false && is_lan6("2001:db8::1") == false);
  CHECK(is_lan6("::ffff:192.168.0.2") && is_lan6("::ffff:8.8.8.8") == false);
}

static void test_plain_http_lan_only(void) {
  char reason[SC_REASON_MAX] = "";
  sc_net_ops ops = net_posix_ops("/nonexistent");
  CHECK(ops.connect(ops.context, "8.8.8.8", 80, false, true, 500, reason) ==
        -2);
  CHECK(strcmp(reason, "plain http for a LAN address only") == 0);
  /* lan_only false: not this check's business (no connect tried here) */
}

static void test_loopback(void) {
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in a;
  socklen_t length = sizeof a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  CHECK(bind(listener, (struct sockaddr*)&a, sizeof a) == 0);
  CHECK(listen(listener, 1) == 0);
  CHECK(getsockname(listener, (struct sockaddr*)&a, &length) == 0);
  uint16_t port = ntohs(a.sin_port);

  char reason[SC_REASON_MAX] = "";
  sc_net_ops ops = net_posix_ops("/nonexistent");
  CHECK(ops.connect(ops.context, "127.0.0.1", port, false, true, 1000,
                    reason) == 0);
  int peer = accept(listener, NULL, NULL);
  CHECK(peer >= 0);
  CHECK(ops.send(ops.context, (const uint8_t*)"ping", 4, 1000) == 0);
  char got[8] = "";
  CHECK(recv(peer, got, 4, MSG_WAITALL) == 4 && memcmp(got, "ping", 4) == 0);
  CHECK(send(peer, "pong", 4, 0) == 4);
  uint8_t back[8];
  CHECK(ops.receive(ops.context, back, sizeof back, 1000) == 4);
  CHECK(memcmp(back, "pong", 4) == 0);
  /* nothing comes: a timeout */
  uint32_t t0 = ops.now_ms(ops.context);
  CHECK(ops.receive(ops.context, back, sizeof back, 100) == -1);
  CHECK(ops.now_ms(ops.context) - t0 >= 90);
  close(peer);
  CHECK(ops.receive(ops.context, back, sizeof back, 1000) == 0);
  ops.close(ops.context);
  /* the connection is free again: a second one goes */
  CHECK(ops.connect(ops.context, "127.0.0.1", port, false, true, 1000,
                    reason) == 0);
  peer = accept(listener, NULL, NULL);
  CHECK(peer >= 0);
  close(peer);
  ops.close(ops.context);
  close(listener);
  /* nobody listens: refused with a reason */
  CHECK(ops.connect(ops.context, "127.0.0.1", port, false, true, 1000,
                    reason) == -1);
  CHECK(reason[0] != 0);
}

/* https with no CA file: refused before any byte, never unverified */
static void test_tls_needs_roots(void) {
  char reason[SC_REASON_MAX] = "";
  sc_net_ops ops = net_posix_ops("/nonexistent/ca.pem");
  CHECK(ops.connect(ops.context, "127.0.0.1", 9, true, false, 500, reason) ==
        -2);
  CHECK(strncmp(reason, "TLS", 3) == 0);
}

/* Tailscale: 100.64.0.0/10 (CGNAT) and fd7a:115c:a1e0::/48 count as
 * LAN; a refusal no retry mends is -2 (the job stops on it) */
static void test_tailscale_and_fatal_refusal(void) {
  CHECK(is_lan4("100.100.1.1") && is_lan4("100.64.0.1"));
  CHECK(is_lan4("100.127.255.255"));
  CHECK(is_lan4("100.128.0.1") == false);
  CHECK(is_lan6("fd7a:115c:a1e0::1") && is_lan6("::ffff:100.100.1.1"));
  CHECK(is_lan6("::ffff:100.128.0.1") == false);
  char reason[SC_REASON_MAX] = "";
  sc_net_ops ops = net_posix_ops("/nonexistent");
  CHECK(ops.connect(ops.context, "100.128.0.1", 80, false, true, 500, reason) ==
        -2);
  CHECK(strcmp(reason, "plain http for a LAN address only") == 0);
  sc_net_ops tls = net_posix_ops("/nonexistent/ca.pem");
  CHECK(tls.connect(tls.context, "127.0.0.1", 9, true, false, 500, reason) ==
        -2);
}

int main(void) {
  test_lan_addresses();
  test_plain_http_lan_only();
  test_loopback();
  test_tls_needs_roots();
  test_tailscale_and_fatal_refusal();
  return TEST_DONE();
}
