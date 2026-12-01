/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_config.h"
#include "sc_record.h"
#include "test/flash_ram.h"
#include "test/ftest.h"

#define FACTORY_SECTION_AT 0x2000
#define SCANNER_SECTION_AT 0x10000

static flash_ram g_ram;
static sc_flash g_flash;

static sc_config make_config(void) {
  sc_config config;
  memset(&config, 0, sizeof config);
  CHECK(sc_config_add_network(&config, "Office", "") == 0);
  CHECK(sc_config_add_network(&config, "Home Net", "correct horse") == 0);
  memcpy(config.name, "Darkroom", 9);
  for(uint32_t i = 0; i < SC_CONFIG_PAIRING_BYTES; i++)
    config.pairing_secret[i] = (uint8_t)(0xA0 + i);
  return config;
}

static bool is_same(const sc_config* a, const sc_config* b) {
  if(a->network_count != b->network_count) return false;
  for(uint32_t i = 0; i < a->network_count; i++) {
    if(strcmp(a->networks[i].ssid, b->networks[i].ssid) != 0) return false;
    if(strcmp(a->networks[i].psk, b->networks[i].psk) != 0) return false;
  }
  return strcmp(a->name, b->name) == 0 &&
         memcmp(a->pairing_secret, b->pairing_secret,
                sizeof a->pairing_secret) == 0;
}

static void test_pack_places_every_byte(void) {
  sc_config config = make_config();
  uint8_t payload[SC_CONFIG_PAYLOAD_BYTES];
  CHECK(sc_config_pack(&config, payload) == 0);
  CHECK(SC_CONFIG_PAYLOAD_BYTES == 358);
  CHECK(payload[0] == 1);
  CHECK(payload[1] == 2);
  CHECK(payload[2] == 8);
  CHECK(memcmp(payload + 3, "Home Net", 8) == 0);
  CHECK(payload[3 + 8] == 0);
  CHECK(payload[35] == 13);
  CHECK(memcmp(payload + 36, "correct horse", 13) == 0);
  CHECK(payload[36 + 13] == 0);
  CHECK(payload[99] == 6);
  CHECK(memcmp(payload + 100, "Office", 6) == 0);
  CHECK(payload[99 + 33] == 0);
  for(uint32_t i = 196; i < 293; i++) CHECK(payload[i] == 0);
  CHECK(payload[293] == 8);
  CHECK(memcmp(payload + 294, "Darkroom", 8) == 0);
  CHECK(payload[302] == 0);
  CHECK(payload[326] == 0xA0);
  CHECK(payload[357] == 0xA0 + 31);
}

static void test_unpack_refuses_out_of_range_fields(void) {
  sc_config config = make_config();
  sc_config back;
  uint8_t payload[SC_CONFIG_PAYLOAD_BYTES];
  uint8_t bad[SC_CONFIG_PAYLOAD_BYTES + 1];
  CHECK(sc_config_pack(&config, payload) == 0);
  CHECK(sc_config_unpack(payload, sizeof payload, &back) == 0);
  CHECK(is_same(&config, &back));

  memcpy(bad, payload, sizeof payload);
  bad[0] = 2;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  CHECK(back.network_count == 0);
  CHECK(sc_config_unpack(payload, sizeof payload - 1, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[sizeof payload] = 0;
  CHECK(sc_config_unpack(bad, sizeof bad, &back) == -1);
  CHECK(sc_config_unpack(payload, 0, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[1] = 4;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[2] = 0;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  bad[2] = 33;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[4] = 0;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[35] = 5;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  bad[35] = 64;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[36] = 0x07;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[293] = 33;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
  memcpy(bad, payload, sizeof payload);
  bad[295] = 0;
  CHECK(sc_config_unpack(bad, sizeof payload, &back) == -1);
}

static void test_pack_refuses_and_leaves_out_untouched(void) {
  uint8_t payload[SC_CONFIG_PAYLOAD_BYTES];
  memset(payload, 0x77, sizeof payload);
  sc_config config = make_config();
  config.network_count = 4;
  CHECK(sc_config_pack(&config, payload) == -1);
  config = make_config();
  memcpy(config.networks[0].psk, "short", 6);
  CHECK(sc_config_pack(&config, payload) == -1);
  config = make_config();
  memset(config.name, 'n', sizeof config.name);
  CHECK(sc_config_pack(&config, payload) == -1);
  config = make_config();
  config.networks[1].ssid[0] = 0;
  CHECK(sc_config_pack(&config, payload) == -1);
  CHECK(payload[0] == 0x77);
}

static void
test_ieee_802_11_ssid_is_1_to_32_bytes_and_wpa_psk_empty_or_8_to_63_printable(
  void) {
  CHECK(SC_CONFIG_SSID_MAX == 32);
  CHECK(SC_CONFIG_PSK_MIN == 8 && SC_CONFIG_PSK_MAX == 63);
  CHECK(sc_config_is_psk_valid(""));
  CHECK(sc_config_is_psk_valid("1234567") == false);
  CHECK(sc_config_is_psk_valid("12345678"));
  char longest[65];
  memset(longest, 'p', 64);
  longest[63] = 0;
  CHECK(sc_config_is_psk_valid(longest));
  longest[63] = 'p';
  longest[64] = 0;
  CHECK(sc_config_is_psk_valid(longest) == false);
  CHECK(sc_config_is_psk_valid("p\xc3\xa4ssword") == false);
  CHECK(sc_config_is_psk_valid("tab\tinside") == false);
  CHECK(sc_config_is_psk_valid("~ !\"#$%&'()*+,-./") == true);
  CHECK(sc_config_is_psk_valid(NULL) == false);
  CHECK(sc_config_is_ssid_valid("") == false);
  CHECK(sc_config_is_ssid_valid("12345678901234567890123456789012"));
  CHECK(sc_config_is_ssid_valid("123456789012345678901234567890123") == false);
}

static void test_networks_newest_first_one_per_ssid_three_at_most(void) {
  sc_config config;
  memset(&config, 0, sizeof config);
  CHECK(sc_config_add_network(&config, "A", "") == 0);
  CHECK(sc_config_add_network(&config, "B", "bbbbbbbb") == 0);
  CHECK(sc_config_add_network(&config, "C", "") == 0);
  CHECK(config.network_count == 3);
  CHECK(strcmp(config.networks[0].ssid, "C") == 0);
  CHECK(strcmp(config.networks[2].ssid, "A") == 0);
  CHECK(sc_config_add_network(&config, "D", "") == 0);
  CHECK(config.network_count == 3);
  CHECK(strcmp(config.networks[0].ssid, "D") == 0);
  CHECK(strcmp(config.networks[1].ssid, "C") == 0);
  CHECK(strcmp(config.networks[2].ssid, "B") == 0);
  CHECK(sc_config_add_network(&config, "B", "new-pass") == 0);
  CHECK(config.network_count == 3);
  CHECK(strcmp(config.networks[0].ssid, "B") == 0);
  CHECK(strcmp(config.networks[0].psk, "new-pass") == 0);
  CHECK(strcmp(config.networks[1].ssid, "D") == 0);
  CHECK(strcmp(config.networks[2].ssid, "C") == 0);
  CHECK(sc_config_add_network(&config, "", "") == -1);
  CHECK(sc_config_add_network(&config, "E", "short") == -1);
  CHECK(strcmp(config.networks[0].ssid, "B") == 0);
}

static void test_add_network_may_take_its_ssid_and_psk_from_the_config(void) {
  sc_config config;
  memset(&config, 0, sizeof config);
  CHECK(sc_config_add_network(&config, "A", "aaaaaaaa") == 0);
  CHECK(sc_config_add_network(&config, "B", "bbbbbbbb") == 0);
  CHECK(sc_config_add_network(&config, config.networks[1].ssid,
                              config.networks[1].psk) == 0);
  CHECK(config.network_count == 2);
  CHECK(strcmp(config.networks[0].ssid, "A") == 0);
  CHECK(strcmp(config.networks[0].psk, "aaaaaaaa") == 0);
  CHECK(strcmp(config.networks[1].ssid, "B") == 0);
}

static void test_save_survives_power_cut_and_wipe_touches_only_the_record(
  void) {
  sc_config config = make_config();
  sc_config back;
  flash_ram_init(&g_ram, &g_flash);
  memset(g_ram.bytes + FACTORY_SECTION_AT, 0x3C, 4096);
  memset(g_ram.bytes + SCANNER_SECTION_AT, 0x5A, 4096);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_EMPTY);
  CHECK(back.network_count == 0);
  CHECK(sc_config_save(&g_flash, &config) == 0);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_FOUND);
  CHECK(is_same(&config, &back));
  CHECK(sc_config_add_network(&config, "Studio", "studio-pass") == 0);
  CHECK(sc_config_save(&g_flash, &config) == 0);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_FOUND);
  CHECK(is_same(&config, &back));
  CHECK(back.network_count == 3);
  memcpy(config.name, "Lab", 4);
  CHECK(sc_config_save(&g_flash, &config) == 0);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_FOUND);
  CHECK(strcmp(back.name, "Lab") == 0);
  memcpy(config.name, "Cut", 4);
  g_ram.programs_before_cut_or_no_cut = 0;
  CHECK(sc_config_save(&g_flash, &config) == -1);
  flash_ram_reboot(&g_ram);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_FOUND);
  CHECK(strcmp(back.name, "Lab") == 0);
  CHECK(sc_config_wipe(&g_flash) == 0);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_EMPTY);
  for(uint32_t i = 0; i < 4096; i++) {
    CHECK(g_ram.bytes[FACTORY_SECTION_AT + i] == 0x3C);
    CHECK(g_ram.bytes[SCANNER_SECTION_AT + i] == 0x5A);
  }
  CHECK(g_ram.has_overprogram == false);
  sc_record record = {&g_flash, SC_CONFIG_OFFSET, SC_CONFIG_COPY_BYTES};
  uint8_t payload[SC_CONFIG_PAYLOAD_BYTES];
  CHECK(sc_config_pack(&config, payload) == 0);
  payload[0] = 9;
  CHECK(sc_record_write(&record, payload, sizeof payload) == 0);
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_EMPTY);
  g_ram.is_read_failing = true;
  CHECK(sc_config_load(&g_flash, &back) == SC_CONFIG_FAILED);
  CHECK(sc_config_load(NULL, &back) == SC_CONFIG_FAILED);
  sc_flash tiny = g_flash;
  tiny.sector_multiple_region_bytes = 4096;
  g_ram.is_read_failing = false;
  CHECK(sc_config_load(&tiny, &back) == SC_CONFIG_FAILED);
  CHECK(sc_config_save(&tiny, &config) == -1);
}

int main(void) {
  test_pack_places_every_byte();
  test_unpack_refuses_out_of_range_fields();
  test_pack_refuses_and_leaves_out_untouched();
  test_ieee_802_11_ssid_is_1_to_32_bytes_and_wpa_psk_empty_or_8_to_63_printable();
  test_networks_newest_first_one_per_ssid_three_at_most();
  test_add_network_may_take_its_ssid_and_psk_from_the_config();
  test_save_survives_power_cut_and_wipe_touches_only_the_record();
  return TEST_DONE();
}
