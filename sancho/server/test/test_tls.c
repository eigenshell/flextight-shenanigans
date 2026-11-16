/* SPDX-License-Identifier: GPL-2.0-or-later */
/* tls.c's SAN check: a certificate is kept while it names every one of
 * the machine's addresses, and remade when one is missing (a new DHCP
 * lease, a new interface) or when it names nothing. */
#include <stddef.h>

#include "test/ftest.h"
#include "tls.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const char* const g_san[] = {"127.0.0.1",   "192.168.1.145",
                                    "100.101.7.3", "localhost",
                                    "sancho",      "sancho.local"};

static void test_kept_while_all_named(void) {
  const char* const ips[] = {"192.168.1.145"};
  const char* const both[] = {"100.101.7.3", "192.168.1.145"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), ips, COUNT(ips)));
  CHECK(tls_san_covers(g_san, COUNT(g_san), both, COUNT(both)));
  /* no LAN address now (cable out): what it names still holds */
  CHECK(tls_san_covers(g_san, COUNT(g_san), NULL, 0));
  /* an address it names that the machine no longer has: kept */
  const char* const fewer[] = {"100.101.7.3"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), fewer, COUNT(fewer)));
}

static void test_remade_when_one_is_missing(void) {
  const char* const moved[] = {"192.168.1.146"};
  const char* const added[] = {"192.168.1.145", "10.0.0.7"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), moved, COUNT(moved)) == false);
  CHECK(tls_san_covers(g_san, COUNT(g_san), added, COUNT(added)) == false);
  /* whole names only: no prefix match */
  const char* const prefix[] = {"192.168.1.14"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), prefix, COUNT(prefix)) == false);
}

static void test_remade_when_it_names_nothing(void) {
  const char* const ips[] = {"192.168.1.145"};
  CHECK(tls_san_covers(NULL, 0, ips, COUNT(ips)) == false);
  CHECK(tls_san_covers(NULL, 0, NULL, 0) == false);
}

int main(void) {
  test_kept_while_all_named();
  test_remade_when_one_is_missing();
  test_remade_when_it_names_nothing();
  return TEST_DONE();
}
