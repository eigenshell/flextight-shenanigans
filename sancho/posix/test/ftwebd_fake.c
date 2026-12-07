/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "addresses.h"
#include "flash_file.h"
#include "ft_microcode.h"
#include "ftwebd.h"
#include "sc_api.h"
#include "sc_app.h"
#include "sc_fake_portal.h"
#include "sc_flash.h"
#include "sc_tls.h"

#define NAMES_FILE_LINE_BYTES 128

typedef char the_fake_portals_lent_reply_leaves_whole_before_the_next_request
  [FTWEBD_CONNECTION_OUT_BYTES >= SC_FAKE_PORTAL_CONNECTION_OUT_BYTES_MIN ? 1
                                                                          : -1];

static const char* g_setup_flash_path_or_null_for_a_temporary_file;
static flash_file g_setup_flash_file;
static sc_flash g_setup_flash;
static sc_fake_portal_config g_fake_portal;

static const ft_microcode_entry SYNTHETIC_TEST_IMAGE = {
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
  "synthetic (tests only)", "ftio's fake scanner"};

static bool takes_the_setup_flash_option(const char* name, const char* value) {
  if(strcmp(name, "--setup-flash") != 0) return false;
  g_setup_flash_path_or_null_for_a_temporary_file = value;
  return true;
}

static int32_t start_the_fake_portal(const sc_platform* platform) {
  if(flash_file_open(
       &g_setup_flash_file, g_setup_flash_path_or_null_for_a_temporary_file,
       SC_FAKE_PORTAL_FLASH_BYTES, SC_FAKE_PORTAL_FLASH_SECTOR_BYTES,
       SC_FAKE_PORTAL_FLASH_PAGE_BYTES, &g_setup_flash) != 0) {
    fprintf(stderr, "ftwebd_fake: cannot open the setup flash file\n");
    return -1;
  }
  g_fake_portal.platform = platform;
  g_fake_portal.flash = &g_setup_flash;
  if(sc_fake_portal_start(&g_fake_portal) != 0) {
    flash_file_close(&g_setup_flash_file);
    fprintf(stderr, "ftwebd_fake: cannot start the fake portal\n");
    return -1;
  }
  return 0;
}

static sc_api_route_result route_the_fakes_own_paths(
  void* context, const sc_conn_request* request, sc_api_reply* reply) {
  (void)context;
  sc_fake_portal_route(request, reply);
  return SC_API_REPLIED;
}

static void trim_the_line_end(char* line) {
  line[strcspn(line, "\r\n")] = '\0';
}

static bool read_names_a_test_gives(sc_tls_names* names) {
  const char* path = getenv("FTWEBD_FAKE_TLS_NAMES");
  if(path == NULL) return false;
  FILE* file = fopen(path, "r");
  if(file == NULL) return false;
  char line[NAMES_FILE_LINE_BYTES];
  memset(names, 0, sizeof *names);
  while(fgets(line, sizeof line, file) != NULL) {
    struct in_addr address;
    trim_the_line_end(line);
    if(inet_pton(AF_INET, line, &address) == 1) {
      addresses_add_ipv4(names, address.s_addr);
    } else {
      addresses_add_dns_name(names, line);
    }
  }
  fclose(file);
  return true;
}

static void fill_outputs_test_knobs_from_the_environment(
  sc_outputs_test_knobs* knobs) {
  const char* auto_ack = getenv("FTWEBD_FAKE_AUTO_ACK");
  knobs->is_every_record_acked_at_once =
    auto_ack != NULL && strcmp(auto_ack, "1") == 0;
  const char* short_scan = getenv("FTWEBD_FAKE_SHORT_SCAN");
  unsigned long scan_number = 0;
  unsigned long long image_lines = 0;
  if(short_scan != NULL &&
     sscanf(short_scan, "%lu:%llu", &scan_number, &image_lines) == 2) {
    knobs->scan_number_to_cut_short_or_zero = (uint32_t)scan_number;
    knobs->image_lines_kept_in_the_cut_scan = image_lines;
  }
}

static void know_the_tested_images_and_the_synthetic_one(
  sc_app_config* config) {
  uint32_t count = ft_microcode_tested_count + 1;
  ft_microcode_entry* known = malloc(count * sizeof *known);
  if(known == NULL) return;
  memcpy(known, ft_microcode_tested, ft_microcode_tested_count * sizeof *known);
  known[count - 1] = SYNTHETIC_TEST_IMAGE;
  config->known_microcode = known;
  config->known_microcode_count = count;
}

static void add_the_fakes_parts(sc_app_config* config) {
  know_the_tested_images_and_the_synthetic_one(config);
  fill_outputs_test_knobs_from_the_environment(&config->outputs_test_knobs);
  config->extra_route_or_null = route_the_fakes_own_paths;
}

static const ftwebd_variant ON_FTIOS_FAKE_SCANNER = {
  "state",
  false,
  takes_the_setup_flash_option,
  start_the_fake_portal,
  read_names_a_test_gives,
  add_the_fakes_parts};

int main(int argc, char** argv) {
  return ftwebd_main(argc, argv, &ON_FTIOS_FAKE_SCANNER);
}
