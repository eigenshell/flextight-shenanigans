/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "qx_cli_address.h"
#include "qx_cli_trust.h"
#include "test/ftest.h"

#define A_FINGERPRINT \
  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
#define B_FINGERPRINT \
  "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100"
#define FILE_TEXT_BYTES 1024

static void test_the_verdicts(void) {
  CHECK(qx_cli_trust_judge("", "", A_FINGERPRINT) == QX_CLI_TRUST_FIRST_USE);
  CHECK(qx_cli_trust_judge(A_FINGERPRINT, "", A_FINGERPRINT) ==
        QX_CLI_TRUST_KNOWN);
  CHECK(qx_cli_trust_judge(A_FINGERPRINT, "", B_FINGERPRINT) ==
        QX_CLI_TRUST_CHANGED);
  CHECK(qx_cli_trust_judge(A_FINGERPRINT, B_FINGERPRINT, B_FINGERPRINT) ==
        QX_CLI_TRUST_PINNED);
  CHECK(qx_cli_trust_judge("", B_FINGERPRINT, A_FINGERPRINT) ==
        QX_CLI_TRUST_NOT_THE_PINNED);
  CHECK(qx_cli_trust_is_accepted(QX_CLI_TRUST_FIRST_USE));
  CHECK(qx_cli_trust_is_accepted(QX_CLI_TRUST_PINNED));
  CHECK(qx_cli_trust_is_accepted(QX_CLI_TRUST_CHANGED) == false);
  CHECK(qx_cli_trust_is_accepted(QX_CLI_TRUST_NOT_THE_PINNED) == false);
}

static void test_a_given_fingerprint_may_have_colons_and_capitals(void) {
  char fingerprint[QX_CLI_FINGERPRINT_BYTES];
  ft_err error = {""};
  CHECK(qx_cli_trust_read_fingerprint(
          "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
          "00:11:22:33:44:55:66:77:88:99:aa:bb:cc:dd:ee:ff",
          fingerprint, &error) == 0);
  CHECK(strcmp(fingerprint, A_FINGERPRINT) == 0);
  CHECK(qx_cli_trust_read_fingerprint("0011", fingerprint, &error) == -1);
  CHECK(qx_cli_trust_read_fingerprint(A_FINGERPRINT "00", fingerprint,
                                      &error) == -1);
  CHECK(qx_cli_trust_read_fingerprint(
          "g0112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
          fingerprint, &error) == -1);
}

static void read_whole_file(const char* path, char* text, size_t capacity) {
  FILE* file = fopen(path, "r");
  CHECK(file != NULL);
  size_t length = fread(text, 1, capacity - 1, file);
  text[length] = '\0';
  fclose(file);
}

static void test_keeping_replaces_only_the_hosts_line(void) {
  char folder[] = "/tmp/test_qx_cli_trust.XXXXXX";
  CHECK(mkdtemp(folder) != NULL);
  char path[QX_CLI_TRUST_PATH_BYTES];
  snprintf(path, sizeof path, "%s/config/qx/known", folder);
  char kept[QX_CLI_FINGERPRINT_BYTES];
  ft_err error = {""};
  CHECK(qx_cli_trust_find(path, "scanner.local", kept, &error) == 0);
  CHECK(kept[0] == '\0');
  CHECK(qx_cli_trust_keep(path, "scanner.local", A_FINGERPRINT, &error) == 0);
  CHECK(qx_cli_trust_keep(path, "192.0.2.2", A_FINGERPRINT, &error) == 0);
  CHECK(qx_cli_trust_keep(path, "scanner.local", B_FINGERPRINT, &error) == 0);
  CHECK(qx_cli_trust_find(path, "scanner.local", kept, &error) == 0);
  CHECK(strcmp(kept, B_FINGERPRINT) == 0);
  CHECK(qx_cli_trust_find(path, "192.0.2.2", kept, &error) == 0);
  CHECK(strcmp(kept, A_FINGERPRINT) == 0);
  CHECK(qx_cli_trust_find(path, "192.0.2.3", kept, &error) == 0);
  CHECK(kept[0] == '\0');
  char text[FILE_TEXT_BYTES];
  read_whole_file(path, text, sizeof text);
  CHECK(strcmp(text, "192.0.2.2 " A_FINGERPRINT "\nscanner.local " B_FINGERPRINT
                     "\n") == 0);
  char command[QX_CLI_TRUST_PATH_BYTES + 16];
  snprintf(command, sizeof command, "rm -rf %s", folder);
  CHECK(system(command) == 0);
}

static void test_the_file_follows_xdg_config_home_else_home(void) {
  char path[QX_CLI_TRUST_PATH_BYTES];
  ft_err error = {""};
  CHECK(setenv("XDG_CONFIG_HOME", "/somewhere/config", 1) == 0);
  CHECK(qx_cli_trust_file_path(path, &error) == 0);
  CHECK(strcmp(path, "/somewhere/config/qx/known_sanchos") == 0);
  CHECK(setenv("XDG_CONFIG_HOME", "relative", 1) == 0);
  CHECK(setenv("HOME", "/users/someone", 1) == 0);
  CHECK(qx_cli_trust_file_path(path, &error) == 0);
  CHECK(strcmp(path, "/users/someone/.config/qx/known_sanchos") == 0);
  CHECK(unsetenv("XDG_CONFIG_HOME") == 0);
  CHECK(unsetenv("HOME") == 0);
  CHECK(qx_cli_trust_file_path(path, &error) == -1);
}

static void test_addresses(void) {
  qx_cli_address address;
  ft_err error = {""};
  CHECK(qx_cli_address_parse("https://scanner.local", &address, &error) == 0);
  CHECK(address.is_tls && strcmp(address.port, "443") == 0);
  CHECK(strcmp(address.authority, "scanner.local") == 0);
  CHECK(qx_cli_address_parse("http://127.0.0.1:8080/", &address, &error) == 0);
  CHECK(address.is_tls == false && strcmp(address.host, "127.0.0.1") == 0);
  CHECK(strcmp(address.port, "8080") == 0);
  CHECK(strcmp(address.authority, "127.0.0.1:8080") == 0);
  CHECK(qx_cli_address_parse("https://[::1]:8443", &address, &error) == 0);
  CHECK(strcmp(address.host, "::1") == 0 && strcmp(address.port, "8443") == 0);
  CHECK(strcmp(address.authority, "[::1]:8443") == 0);
  CHECK(qx_cli_address_parse("ftp://x", &address, &error) == -1);
  CHECK(qx_cli_address_parse("https://x/api", &address, &error) == -1);
  CHECK(qx_cli_address_parse("https://x:0", &address, &error) == -1);
  CHECK(qx_cli_address_parse("https://x:65536", &address, &error) == -1);
  CHECK(qx_cli_address_parse("https://:80", &address, &error) == -1);
  CHECK(qx_cli_address_parse("https://[::1", &address, &error) == -1);
  CHECK(strstr(error.message, "https://[::1: ") == error.message);
}

int main(void) {
  test_the_verdicts();
  test_a_given_fingerprint_may_have_colons_and_capitals();
  test_keeping_replaces_only_the_hosts_line();
  test_the_file_follows_xdg_config_home_else_home();
  test_addresses();
  return TEST_DONE();
}
