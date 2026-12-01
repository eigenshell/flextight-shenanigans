/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_CONFIG_H
#define SC_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

#define SC_CONFIG_NETWORKS 3
#define SC_CONFIG_SSID_MAX 32
#define SC_CONFIG_PSK_MIN 8
#define SC_CONFIG_PSK_MAX 63
#define SC_CONFIG_NAME_MAX_BYTES 32
#define SC_CONFIG_PAIRING_BYTES 32
#define SC_CONFIG_VERSION 1
#define SC_CONFIG_PAYLOAD_BYTES 358
#define SC_CONFIG_OFFSET 0x00000
#define SC_CONFIG_COPY_BYTES 0x1000

typedef struct sc_config_network {
  char ssid[SC_CONFIG_SSID_MAX + 1];
  char psk[SC_CONFIG_PSK_MAX + 1];
} sc_config_network;

typedef struct sc_config {
  uint32_t network_count;
  sc_config_network networks[SC_CONFIG_NETWORKS];
  char name[SC_CONFIG_NAME_MAX_BYTES + 1];
  uint8_t pairing_secret[SC_CONFIG_PAIRING_BYTES];
} sc_config;

typedef enum sc_config_found {
  SC_CONFIG_FOUND,
  SC_CONFIG_EMPTY,
  SC_CONFIG_FAILED
} sc_config_found;

sc_config_found sc_config_load(const sc_flash* flash, sc_config* config);

int32_t sc_config_save(const sc_flash* flash, const sc_config* config);

int32_t sc_config_wipe(const sc_flash* flash);

int32_t sc_config_add_network(sc_config* config, const char* ssid,
                              const char* psk);

int32_t sc_config_pack(const sc_config* config,
                       uint8_t out[SC_CONFIG_PAYLOAD_BYTES]);

int32_t sc_config_unpack(const uint8_t* payload, uint32_t length,
                         sc_config* config);

bool sc_config_is_ssid_valid(const char* ssid);
bool sc_config_is_psk_valid(const char* psk);

#endif
