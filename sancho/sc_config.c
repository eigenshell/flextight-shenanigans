/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_config.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sc_record.h"

/* where each field sits in the payload (the table in sc_config.h) */
#define VERSION_AT 0
#define COUNT_AT 1
#define NETWORKS_AT 2
#define NAME_LENGTH_AT 293
#define NAME_AT 294
#define PAIRING_AT 326
/* inside one network's slot */
#define SSID_LENGTH_AT 0
#define SSID_AT 1
#define PSK_LENGTH_AT 33
#define PSK_AT 34
#define NETWORK_BYTES 97
/* printable ASCII, the only characters a WPA passphrase may hold */
#define FIRST_PRINTABLE 0x20
#define LAST_PRINTABLE 0x7E

/* the config record's place in the data partition (plan S2) */
static sc_record get_record(const sc_flash* flash) {
  sc_record record = {flash, SC_CONFIG_OFFSET, SC_CONFIG_COPY_BYTES};
  return record;
}

/* text's length, but counting no further than limit + 1: enough to
 * tell "too long" without walking a string that never ends */
static uint32_t get_bounded_length(const char* text, uint32_t limit) {
  uint32_t length = 0;
  while(length <= limit && text[length] != 0) length++;
  return length;
}

/* true when the bytes are all printable ASCII */
static bool is_printable_ascii(const uint8_t* bytes, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    if(bytes[i] < FIRST_PRINTABLE || bytes[i] > LAST_PRINTABLE) return false;
  }
  return true;
}

/* true when none of the bytes is NUL (they become a C string) */
static bool has_no_nul(const uint8_t* bytes, uint32_t length) {
  return memchr(bytes, 0, length) == NULL;
}

bool sc_config_is_ssid_valid(const char* ssid) {
  if(ssid == NULL) return false;
  uint32_t length = get_bounded_length(ssid, SC_CONFIG_SSID_MAX);
  return length >= 1 && length <= SC_CONFIG_SSID_MAX;
}

bool sc_config_is_psk_valid(const char* psk) {
  if(psk == NULL) return false;
  uint32_t length = get_bounded_length(psk, SC_CONFIG_PSK_MAX);
  if(length == 0) return true;
  if(length < SC_CONFIG_PSK_MIN || length > SC_CONFIG_PSK_MAX) return false;
  /* safe: char to uint8_t keeps the byte as it is */
  return is_printable_ascii((const uint8_t*)psk, length);
}

/* true when name fits (0..32 bytes) */
static bool is_name_valid(const char* name) {
  return get_bounded_length(name, SC_CONFIG_NAME_MAX) <= SC_CONFIG_NAME_MAX;
}

int32_t sc_config_pack(const sc_config* config,
                       uint8_t out[SC_CONFIG_PAYLOAD_BYTES]) {
  if(config->network_count > SC_CONFIG_NETWORKS) return -1;
  for(uint32_t i = 0; i < config->network_count; i++) {
    if(sc_config_is_ssid_valid(config->networks[i].ssid) == false) return -1;
    if(sc_config_is_psk_valid(config->networks[i].psk) == false) return -1;
  }
  if(is_name_valid(config->name) == false) return -1;

  /* unused slots and padding stay 0 */
  memset(out, 0, SC_CONFIG_PAYLOAD_BYTES);
  out[VERSION_AT] = SC_CONFIG_VERSION;
  /* safe: at most SC_CONFIG_NETWORKS, checked above */
  out[COUNT_AT] = (uint8_t)config->network_count;
  for(uint32_t i = 0; i < config->network_count; i++) {
    uint8_t* slot = out + NETWORKS_AT + i * NETWORK_BYTES;
    const sc_config_network* network = &config->networks[i];
    /* safe: the lengths were checked above (at most 32 and 63) */
    uint32_t ssid_length = (uint32_t)strlen(network->ssid);
    uint32_t psk_length = (uint32_t)strlen(network->psk);
    slot[SSID_LENGTH_AT] = (uint8_t)ssid_length;
    memcpy(slot + SSID_AT, network->ssid, ssid_length);
    slot[PSK_LENGTH_AT] = (uint8_t)psk_length;
    memcpy(slot + PSK_AT, network->psk, psk_length);
  }
  uint32_t name_length = (uint32_t)strlen(config->name);
  out[NAME_LENGTH_AT] = (uint8_t)name_length;
  memcpy(out + NAME_AT, config->name, name_length);
  memcpy(out + PAIRING_AT, config->pairing, SC_CONFIG_PAIRING_BYTES);
  return 0;
}

int32_t sc_config_unpack(const uint8_t* payload, uint32_t length,
                         sc_config* config) {
  memset(config, 0, sizeof *config);
  /* the version first: another version may well be another length */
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
    /* the struct was zeroed: each string ends in its NUL already */
    memcpy(config->networks[i].ssid, slot + SSID_AT, ssid_length);
    memcpy(config->networks[i].psk, slot + PSK_AT, psk_length);
  }
  uint32_t name_length = payload[NAME_LENGTH_AT];
  if(name_length > SC_CONFIG_NAME_MAX) return -1;
  if(has_no_nul(payload + NAME_AT, name_length) == false) return -1;
  memcpy(config->name, payload + NAME_AT, name_length);
  memcpy(config->pairing, payload + PAIRING_AT, SC_CONFIG_PAIRING_BYTES);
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
  /* copied first: ssid or psk may point into config itself */
  sc_config_network added;
  memset(&added, 0, sizeof added);
  memcpy(added.ssid, ssid, strlen(ssid) + 1);
  memcpy(added.psk, psk, strlen(psk) + 1);
  sc_config_network* networks = config->networks;
  uint32_t count = config->network_count;
  /* an older entry with the same SSID goes: the ones after it move up
   * one place */
  for(uint32_t i = 0; i < count; i++) {
    if(strcmp(networks[i].ssid, added.ssid) != 0) continue;
    memmove(&networks[i], &networks[i + 1],
            (count - i - 1) * sizeof networks[0]);
    count--;
    break;
  }
  /* full: the oldest (last) goes */
  if(count == SC_CONFIG_NETWORKS) count--;
  /* every entry one place down, the new one first */
  memmove(&networks[1], &networks[0], count * sizeof networks[0]);
  networks[0] = added;
  count++;
  /* the slots past the list stay zero, as a fresh config's */
  memset(&networks[count], 0,
         (SC_CONFIG_NETWORKS - count) * sizeof networks[0]);
  config->network_count = count;
  return 0;
}
