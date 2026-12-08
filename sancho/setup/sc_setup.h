/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SETUP_H
#define SC_SETUP_H

#include <stdbool.h>
#include <stdint.h>

#include "sc_config.h"
#include "sc_flash.h"

#define SC_SETUP_AP_ADDRESS "192.168.4.1"
#define SC_SETUP_AP_ADDRESS_BYTES {192, 168, 4, 1}
#define SC_SETUP_JOIN_TIMEOUT_MS 30000
#define SC_SETUP_CLOSE_AFTER_MS 10000
#define SC_SETUP_SCAN_MAX 24
#define SC_SETUP_BODY_MAX 1024
#define SC_SETUP_TEXT_OF_A_NUMBER(number) #number
#define SC_SETUP_TEXT_OF_THE_VALUE(macro) SC_SETUP_TEXT_OF_A_NUMBER(macro)
#define SC_SETUP_BODY_TOO_LONG_MESSAGE \
  "body: at most " SC_SETUP_TEXT_OF_THE_VALUE(SC_SETUP_BODY_MAX) " bytes"
#define SC_SETUP_REPLY_MAX 4096
#define SC_SETUP_MANAGED_BY_THE_SYSTEM_MESSAGE \
  "the system this runs on manages its network"

typedef enum sc_setup_auth {
  SC_SETUP_AUTH_OPEN,
  SC_SETUP_AUTH_WPA,
  SC_SETUP_AUTH_WPA2,
  SC_SETUP_AUTH_WPA3
} sc_setup_auth;

typedef struct sc_setup_network {
  char ssid[SC_CONFIG_SSID_MAX + 1];
  int16_t rssi_dbm;
  sc_setup_auth auth;
} sc_setup_network;

typedef enum sc_setup_join {
  SC_SETUP_JOIN_BUSY,
  SC_SETUP_JOIN_CONNECTED,
  SC_SETUP_JOIN_FAILED
} sc_setup_join;

typedef enum sc_setup_reason {
  SC_SETUP_REASON_NONE,
  SC_SETUP_REASON_PASSWORD,
  SC_SETUP_REASON_NO_NETWORK,
  SC_SETUP_REASON_NO_DHCP,
  SC_SETUP_REASON_TIMEOUT,
  SC_SETUP_REASON_OTHER
} sc_setup_reason;

typedef struct sc_setup_radio {
  int32_t (*scan_start)(void* ctx);
  int32_t (*scan_results)(void* ctx, sc_setup_network* raw_out,
                          uint32_t capacity, bool* is_still_scanning);
  int32_t (*join_start)(void* ctx, const char* ssid,
                        const char* psk_or_empty_when_open);
  sc_setup_join (*join_poll)(void* ctx, sc_setup_reason* reason_when_failed,
                             uint8_t ipv4_a_b_c_d_when_connected[4]);
  void (*ap_close)(void* ctx);
  int32_t (*fill_random)(void* ctx, uint8_t* random_bytes_out, uint32_t length);
  void* ctx;
} sc_setup_radio;

typedef enum sc_setup_kind {
  SC_SETUP_SELF_FLASHED,
  SC_SETUP_LICENSED
} sc_setup_kind;

typedef struct sc_setup_device {
  char unique_id_last_4_hex_upper[5];
  char ap_ssid[SC_CONFIG_SSID_MAX + 1];
  sc_setup_kind kind;
  char certificate_sha256_hex_or_empty[65];
} sc_setup_device;

typedef enum sc_setup_state {
  SC_SETUP_IDLE,
  SC_SETUP_JOINING,
  SC_SETUP_CONNECTED,
  SC_SETUP_FAILED,
  SC_SETUP_DONE
} sc_setup_state;

#define SC_SETUP_REPLY_CACHE_CONTROL "no-store"
#define SC_SETUP_REPLY_CONNECTION "close"

typedef struct sc_setup_reply {
  uint16_t status;
  const char* content_type;
  const uint8_t* body;
  uint32_t body_length;
  const char* content_encoding;
  const char* location;
} sc_setup_reply;

typedef struct sc_setup {
  const sc_flash* flash;
  const sc_setup_radio* radio;
  const sc_setup_device* device;
  sc_config saved_config;
  bool has_saved_config;
  sc_config config_built_off_the_stack_so_a_failed_save_keeps_the_old;
  sc_setup_state state;
  sc_setup_reason last_join_failure;
  uint8_t joined_ipv4[4];
  sc_config_network last_join_network;
  char posted_name_or_empty_to_keep[SC_CONFIG_NAME_MAX_BYTES + 1];
  bool is_join_clock_started;
  uint32_t join_clock_start_ms;
  bool is_close_clock_started;
  uint32_t close_clock_start_ms;
  bool is_ap_closed;
  uint8_t first_done_reply[256];
  uint32_t first_done_reply_length;
  sc_setup_network scan_scratch[SC_SETUP_SCAN_MAX];
  uint8_t last_reply_json[SC_SETUP_REPLY_MAX];
} sc_setup;

int32_t sc_setup_init(sc_setup* setup, const sc_flash* flash_outliving_setup,
                      const sc_setup_radio* radio_outliving_setup,
                      const sc_setup_device* device_outliving_setup);

void sc_setup_handle(sc_setup* setup, const char* method,
                     const char* host_header_or_empty, const char* path,
                     const char* body_or_null, uint32_t body_length,
                     sc_setup_reply* reply);

void sc_setup_handle_managed_by_the_system(const char* method, const char* path,
                                           sc_setup_reply* reply);

void sc_setup_poll(sc_setup* setup, uint32_t now_ms);

bool sc_setup_has_network(const sc_setup* setup);

const sc_config* sc_setup_saved_config(const sc_setup* setup);

bool sc_setup_is_ap_closed(const sc_setup* setup);

#endif
