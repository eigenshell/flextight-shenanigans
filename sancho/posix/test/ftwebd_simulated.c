/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "flash_file.h"
#include "ft_microcode.h"
#include "ftwebd.h"
#include "sc_app.h"
#include "sc_machine_names.h"
#include "scripted_wifi.h"

#define ADDRESSES_FILE_LINE_BYTES 128

static const char* g_setup_flash_path_or_null_for_a_temporary_file;
static flash_file g_setup_flash_file;
static sc_flash g_setup_flash;

static const ft_microcode_entry SYNTHETIC_TEST_IMAGE = {
  "3440e61717dec13601fb882c503bc3b9ecbed60732dfabdac2d4c24c5103bae4",
  "synthetic (tests only)", "the simulated scanner"};

static bool takes_the_setup_flash_option(const char* name, const char* value) {
  if(strcmp(name, "--setup-flash") != 0) return false;
  g_setup_flash_path_or_null_for_a_temporary_file = value;
  return true;
}

static int32_t start_the_scripted_wifi(const sc_platform* platform) {
  if(flash_file_open(
       &g_setup_flash_file, g_setup_flash_path_or_null_for_a_temporary_file,
       SCRIPTED_WIFI_FLASH_BYTES, SCRIPTED_WIFI_FLASH_SECTOR_BYTES,
       SCRIPTED_WIFI_FLASH_PAGE_BYTES, &g_setup_flash) != 0) {
    fprintf(stderr, "ftwebd_simulated: cannot open the setup flash file\n");
    return -1;
  }
  if(scripted_wifi_start(platform, &g_setup_flash) != 0) {
    flash_file_close(&g_setup_flash_file);
    fprintf(stderr, "ftwebd_simulated: cannot start the scripted Wi-Fi\n");
    return -1;
  }
  return 0;
}

static void trim_the_line_end(char* line) {
  line[strcspn(line, "\r\n")] = '\0';
}

static bool read_the_addresses_a_test_gives(sc_machine_addresses* addresses) {
  const char* path = getenv("FTWEBD_SIMULATED_ADDRESSES");
  if(path == NULL) return false;
  FILE* file = fopen(path, "r");
  if(file == NULL) return false;
  char line[ADDRESSES_FILE_LINE_BYTES];
  memset(addresses, 0, sizeof *addresses);
  while(fgets(line, sizeof line, file) != NULL) {
    struct in_addr address;
    trim_the_line_end(line);
    if(inet_pton(AF_INET, line, &address) == 1) {
      sc_machine_addresses_add_ipv4(addresses, address.s_addr);
    } else {
      sc_machine_addresses_set_host_name(addresses, line);
    }
  }
  fclose(file);
  return true;
}

typedef struct page_clock_record {
  uint64_t wall_ms;
  uint64_t page_ms;
} page_clock_record;

static int g_page_clock_descriptor;

static uint32_t read_the_page_clock(void* unused_context) {
  (void)unused_context;
  struct stat file;
  page_clock_record newest;
  if(fstat(g_page_clock_descriptor, &file) != 0 ||
     pread(g_page_clock_descriptor, &newest, sizeof newest,
           file.st_size - (off_t)sizeof newest) != (ssize_t)sizeof newest) {
    fprintf(stderr, "ftwebd_simulated: cannot read the page clock\n");
    abort();
  }
  uint32_t ms_wrapping_at_2_to_the_32 = (uint32_t)newest.page_ms;
  return ms_wrapping_at_2_to_the_32;
}

static void run_the_app_on_the_page_clock_when_given(sc_app_config* config) {
  const char* path = getenv("FTWEBD_SIMULATED_PAGE_CLOCK");
  if(path == NULL) return;
  g_page_clock_descriptor = open(path, O_RDONLY | O_CLOEXEC);
  if(g_page_clock_descriptor < 0) {
    fprintf(stderr, "ftwebd_simulated: cannot open %s\n", path);
    exit(1);
  }
  static sc_platform on_the_page_clock;
  on_the_page_clock = *config->platform;
  on_the_page_clock.now_ms = read_the_page_clock;
  config->platform = &on_the_page_clock;
}

static void fill_outputs_test_knobs_from_the_environment(
  sc_outputs_test_knobs* knobs) {
  const char* auto_ack = getenv("FTWEBD_SIMULATED_AUTO_ACK");
  knobs->is_every_record_acked_at_once =
    auto_ack != NULL && strcmp(auto_ack, "1") == 0;
  const char* short_scan = getenv("FTWEBD_SIMULATED_SHORT_SCAN");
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
  run_the_app_on_the_page_clock_when_given(config);
  fill_outputs_test_knobs_from_the_environment(&config->outputs_test_knobs);
}

static const ftwebd_variant ON_THE_SIMULATED_SCANNER = {
  "state",
  false,
  takes_the_setup_flash_option,
  start_the_scripted_wifi,
  read_the_addresses_a_test_gives,
  add_the_fakes_parts};

int main(int argc, char** argv) {
  return ftwebd_main(argc, argv, &ON_THE_SIMULATED_SCANNER);
}
