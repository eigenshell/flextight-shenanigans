/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_config.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_record.h"

#define VERSION_AT 0
#define COUNT_AT 1
#define NETWORKS_AT 2
#define NAME_LENGTH_AT 293
#define NAME_AT 294
#define PAIRING_AT 326
#define SSID_LENGTH_AT 0
#define SSID_AT 1
#define PSK_LENGTH_AT 33
#define PSK_AT 34
#define NETWORK_BYTES 97
#define FIRST_PRINTABLE 0x20
#define LAST_PRINTABLE 0x7E

static sc_record get_record(const sc_flash* flash) {
  sc_record record = {flash, SC_CONFIG_OFFSET, SC_CONFIG_COPY_BYTES};
  return record;
}

static uint32_t get_length_stopping_past_limit(const char* text,
                                               uint32_t limit) {
  uint32_t length = 0;
  while(length <= limit && text[length] != 0) length++;
  return length;
}

static bool is_printable_ascii_byte(uint8_t byte) {
  return byte >= FIRST_PRINTABLE && byte <= LAST_PRINTABLE;
}

static bool is_printable_ascii(const uint8_t* bytes, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    if(is_printable_ascii_byte(bytes[i]) == false) return false;
  }
  return true;
}

static bool is_printable_ascii_text(const char* text, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    if(is_printable_ascii_byte(text[i]) == false) return false;
  }
  return true;
}

static bool has_no_nul(const uint8_t* bytes, uint32_t length) {
  return memchr(bytes, 0, length) == NULL;
}

bool sc_config_is_ssid_valid(const char* ssid) {
  if(ssid == NULL) return false;
  uint32_t length = get_length_stopping_past_limit(ssid, SC_CONFIG_SSID_MAX);
  return length >= 1 && length <= SC_CONFIG_SSID_MAX;
}

bool sc_config_is_psk_valid(const char* psk) {
  if(psk == NULL) return false;
  uint32_t length = get_length_stopping_past_limit(psk, SC_CONFIG_PSK_MAX);
  if(length == 0) return true;
  if(length < SC_CONFIG_PSK_MIN || length > SC_CONFIG_PSK_MAX) return false;
  return is_printable_ascii_text(psk, length);
}

static bool is_name_valid(const char* name) {
  return get_length_stopping_past_limit(name, SC_CONFIG_NAME_MAX_BYTES) <=
         SC_CONFIG_NAME_MAX_BYTES;
}

int32_t sc_config_pack(const sc_config* config,
                       uint8_t out[SC_CONFIG_PAYLOAD_BYTES]) {
  if(config->network_count > SC_CONFIG_NETWORKS) return -1;
  for(uint32_t i = 0; i < config->network_count; i++) {
    if(sc_config_is_ssid_valid(config->networks[i].ssid) == false) return -1;
    if(sc_config_is_psk_valid(config->networks[i].psk) == false) return -1;
  }
  if(is_name_valid(config->name) == false) return -1;

  memset(out, 0, SC_CONFIG_PAYLOAD_BYTES);
  out[VERSION_AT] = SC_CONFIG_VERSION;
  out[COUNT_AT] = (uint8_t)config->network_count;
  for(uint32_t i = 0; i < config->network_count; i++) {
    uint8_t* slot = out + NETWORKS_AT + i * NETWORK_BYTES;
    const sc_config_network* network = &config->networks[i];
    uint32_t ssid_length =
      get_length_stopping_past_limit(network->ssid, SC_CONFIG_SSID_MAX);
    uint32_t psk_length =
      get_length_stopping_past_limit(network->psk, SC_CONFIG_PSK_MAX);
    slot[SSID_LENGTH_AT] = (uint8_t)ssid_length;
    memcpy(slot + SSID_AT, network->ssid, ssid_length);
    slot[PSK_LENGTH_AT] = (uint8_t)psk_length;
    memcpy(slot + PSK_AT, network->psk, psk_length);
  }
  uint32_t name_length = (uint32_t)strlen(config->name);
  out[NAME_LENGTH_AT] = (uint8_t)name_length;
  memcpy(out + NAME_AT, config->name, name_length);
  memcpy(out + PAIRING_AT, config->pairing_secret, SC_CONFIG_PAIRING_BYTES);
  return 0;
}

int32_t sc_config_unpack(const uint8_t* payload, uint32_t length,
                         sc_config* config) {
  memset(config, 0, sizeof *config);
  if(length < 1 || payload[VERSION_AT] != SC_CONFIG_VERSION) return -1;
  if(length != SC_CONFIG_PAYLOAD_BYTES) return -1;
  uint32_t count = payload[COUNT_AT];
  if(count > SC_CONFIG_NETWORKS) return -1;
  for(uint32_t i = 0; i < count; i++) {
    const uint8_t* slot = payload + NETWORKS_AT + i * NETWORK_BYTES;
    uint32_t ssid_length = slot[SSID_LENGTH_AT];
    uint32_t psk_length = slot[PSK_LENGTH_AT];
    if(ssid_length < 1 || ssid_length > SC_CONFIG_SSID_MAX) return -1;
    if(has_no_nul(slot + SSID_AT, ssid_length) == false) return -1;
    if(psk_length > SC_CONFIG_PSK_MAX) return -1;
    if(psk_length > 0 && psk_length < SC_CONFIG_PSK_MIN) return -1;
    if(is_printable_ascii(slot + PSK_AT, psk_length) == false) return -1;
    memcpy(config->networks[i].ssid, slot + SSID_AT, ssid_length);
    memcpy(config->networks[i].psk, slot + PSK_AT, psk_length);
  }
  uint32_t name_length = payload[NAME_LENGTH_AT];
  if(name_length > SC_CONFIG_NAME_MAX_BYTES) return -1;
  if(has_no_nul(payload + NAME_AT, name_length) == false) return -1;
  memcpy(config->name, payload + NAME_AT, name_length);
  memcpy(config->pairing_secret, payload + PAIRING_AT, SC_CONFIG_PAIRING_BYTES);
  config->network_count = count;
  return 0;
}

sc_config_found sc_config_load(const sc_flash* flash, sc_config* config) {
  memset(config, 0, sizeof *config);
  if(flash == NULL) return SC_CONFIG_FAILED;
  sc_record record = get_record(flash);
  if(sc_record_fits(&record) == false) return SC_CONFIG_FAILED;
  uint8_t payload[SC_CONFIG_PAYLOAD_BYTES];
  uint32_t length = 0;
  switch(sc_record_read(&record, payload, sizeof payload, &length)) {
    case SC_RECORD_FOUND:
      break;
    case SC_RECORD_EMPTY:
      return SC_CONFIG_EMPTY;
    case SC_RECORD_FAILED:
      return SC_CONFIG_FAILED;
  }
  if(sc_config_unpack(payload, length, config) != 0) return SC_CONFIG_EMPTY;
  return SC_CONFIG_FOUND;
}

int32_t sc_config_save(const sc_flash* flash, const sc_config* config) {
  if(flash == NULL) return -1;
  uint8_t payload[SC_CONFIG_PAYLOAD_BYTES];
  if(sc_config_pack(config, payload) != 0) return -1;
  sc_record record = get_record(flash);
  return sc_record_write(&record, payload, sizeof payload);
}

int32_t sc_config_wipe(const sc_flash* flash) {
  if(flash == NULL) return -1;
  sc_record record = get_record(flash);
  return sc_record_wipe(&record);
}

int32_t sc_config_add_network(sc_config* config, const char* ssid,
                              const char* psk) {
  if(sc_config_is_ssid_valid(ssid) == false) return -1;
  if(sc_config_is_psk_valid(psk) == false) return -1;
  if(config->network_count > SC_CONFIG_NETWORKS) return -1;
  sc_config_network added;
  memset(&added, 0, sizeof added);
  memcpy(added.ssid, ssid, strlen(ssid) + 1);
  memcpy(added.psk, psk, strlen(psk) + 1);
  sc_config_network* networks = config->networks;
  uint32_t count = config->network_count;
  for(uint32_t i = 0; i < count; i++) {
    if(strcmp(networks[i].ssid, added.ssid) != 0) continue;
    memmove(&networks[i], &networks[i + 1],
            (count - i - 1) * sizeof networks[0]);
    count--;
    break;
  }
  if(count == SC_CONFIG_NETWORKS) count--;
  memmove(&networks[1], &networks[0], count * sizeof networks[0]);
  networks[0] = added;
  count++;
  memset(&networks[count], 0,
         (SC_CONFIG_NETWORKS - count) * sizeof networks[0]);
  config->network_count = count;
  return 0;
}
