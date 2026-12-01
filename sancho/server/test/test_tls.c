/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>

#include "test/ftest.h"
#include "tls.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const char* const g_san[] = {"127.0.0.1",   "192.168.1.145",
                                    "100.101.7.3", "localhost",
                                    "scanner",     "scanner.local"};

static void test_kept_while_all_named(void) {
  const char* const ips[] = {"192.168.1.145"};
  const char* const both[] = {"100.101.7.3", "192.168.1.145"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), ips, COUNT(ips)));
  CHECK(tls_san_covers(g_san, COUNT(g_san), both, COUNT(both)));
}

static void test_kept_with_no_address_at_all(void) {
  CHECK(tls_san_covers(g_san, COUNT(g_san), NULL, 0));
}

static void test_kept_when_a_named_address_is_gone(void) {
  const char* const fewer[] = {"100.101.7.3"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), fewer, COUNT(fewer)));
}

static void test_remade_when_one_is_missing(void) {
  const char* const moved[] = {"192.168.1.146"};
  const char* const added[] = {"192.168.1.145", "10.0.0.7"};
  CHECK(tls_san_covers(g_san, COUNT(g_san), moved, COUNT(moved)) == false);
  CHECK(tls_san_covers(g_san, COUNT(g_san), added, COUNT(added)) == false);
}

static void test_remade_when_the_address_only_prefixes_a_name(void) {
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
  test_kept_with_no_address_at_all();
  test_kept_when_a_named_address_is_gone();
  test_remade_when_one_is_missing();
  test_remade_when_the_address_only_prefixes_a_name();
  test_remade_when_it_names_nothing();
  return TEST_DONE();
}
