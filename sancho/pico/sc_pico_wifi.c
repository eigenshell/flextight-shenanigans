/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_wifi.h"

#include <hardware/gpio.h>
#include <hardware/structs/ioqspi.h>
#include <hardware/structs/sio.h>
#include <hardware/sync.h>
#include <pico/cyw43_arch.h>
#include <pico/error.h>
#include <pico/flash.h>
#include <pico/rand.h>
#include <pico/sha256.h>
#include <pico/unique_id.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lwip/ip4_addr.h"
#include "lwip/netif.h"
#include "lwip/sys.h"
#include "sc_config.h"
#include "sc_pico_flash.h"
#include "sc_pico_log.h"
#include "sc_pico_net.h"
#include "sc_portal.h"
#include "sc_setup.h"

#define SETUP_POLL_PERIOD_MS 100
#define DEAUTH_STATIONS_MAX 8
#define MAC_BYTES 6
#define SCB_VAL_REASON_BYTES 4
#define BASE32_BITS_PER_SYMBOL 5u
#define IEEE80211_REASON_DEAUTH_LEAVING 3
#define WLC_SCB_DEAUTHENTICATE_FOR_REASON 201u
#define CYW43_IOCTL_SET(command) (((command) << 1) | 1u)
#define IOCTL_SET_DEAUTH_FOR_REASON \
  CYW43_IOCTL_SET(WLC_SCB_DEAUTHENTICATE_FOR_REASON)
#define DEAUTH_FRAMES_DRAIN_MS 50
#define JOIN_TIMEOUT_MS 20000
#define DHCP_LEASE_AFTER_ASSOCIATION_TIMEOUT_MS 10000
#define SAVED_NETWORKS_RETRY_PAUSE_MS 10000
#define SAVED_NETWORKS_RETRY_PAUSE_WITH_AP_OPEN_MS 60000
#define RECOVERY_PORTAL_QUIET_MS (5u * 60u * 1000u)
#define NETWORK_RESET_BOOTSEL_HOLD_MS 5000
#define NETWORK_RESET_WINDOW_AFTER_BOOT_MS 30000
#define AP_PASSWORD_LENGTH 10
#define PASSWORD_SEED_PREFIX "sancho-ap:"
#define SCAN_MAX SC_SETUP_SCAN_MAX
_Static_assert(SCAN_MAX <= INT32_MAX, "a scan count fits an int32_t");
#define CYW43_SCAN_AUTH_WEP 1u
#define CYW43_SCAN_AUTH_WPA 2u
#define CYW43_SCAN_AUTH_RSN 4u
#define BOOTSEL_SETTLE_LOOPS 1000
#define THE_AP_IS_THE_PHONES_ROUTER_AND_DNS true

typedef enum station_phase {
  STATION_IDLE,
  STATION_JOINING,
  STATION_UP_WITH_ADDRESS,
  STATION_FAILED
} station_phase;

typedef struct scanned_network {
  sc_setup_network shown;
  uint8_t cyw43_auth_mode_bits;
} scanned_network;

typedef struct cyw43_requests_deferred_out_of_lwip_callbacks {
  bool is_scan_requested;
  bool is_join_requested;
  bool is_ap_close_requested;
  sc_config_network join_target;
} cyw43_requests_deferred_out_of_lwip_callbacks;

typedef struct wifi_state {
  bool is_enabled;
  sc_flash flash;
  sc_setup setup;
  bool is_setup_ready;
  sc_setup_device device;
  sc_setup_radio radio;
  char ap_password[AP_PASSWORD_LENGTH + 1];
  bool is_ap_open;
  bool is_ap_opened_for_recovery;
  cyw43_requests_deferred_out_of_lwip_callbacks deferred;
  scanned_network last_scan[SCAN_MAX];
  uint32_t scan_count;
  bool is_scan_running;
  station_phase phase;
  sc_setup_reason failure;
  char station_ssid[SC_CONFIG_SSID_MAX + 1];
  uint32_t join_started_ms;
  bool is_waiting_for_dhcp;
  uint32_t associated_ms;
  bool is_portal_driving;
  uint32_t portal_request_ms;
  uint32_t next_saved_network_index;
  bool is_pausing;
  uint32_t pause_started_ms;
  uint32_t boot_ms;
  uint32_t last_poll_ms;
  bool is_bootsel_timed;
  uint32_t bootsel_since_ms;
  bool is_network_reset_done;
} wifi_state;

static wifi_state wifi;
static sc_pico_dhcp_server ap_dhcp;

#if defined(CYW43_USE_OTP_MAC) && CYW43_USE_OTP_MAC == 0
#error "CYW43_USE_OTP_MAC=0 gives an all-zero MAC: a BSSID no phone lists"
#endif

static void wipe_passphrase_copy(sc_config_network* network) {
  memset(network, 0, sizeof *network);
}

static char hex_digit_to_upper(char character) {
  if(character >= 'a' && character <= 'f') {
    return (char)(character - ('a' - 'A'));
  }
  return character;
}

static const uint8_t* bytes_of_text(const char* text) {
  return (const uint8_t*)text;
}

static uint32_t base32_value_at(const uint8_t* bytes, uint32_t symbol_index) {
  uint32_t first_bit = BASE32_BITS_PER_SYMBOL * symbol_index;
  uint32_t two_bytes_around =
    ((uint32_t)bytes[first_bit / 8] << 8) | bytes[first_bit / 8 + 1];
  uint32_t shift_to_low_bits = 16 - BASE32_BITS_PER_SYMBOL - first_bit % 8;
  return (two_bytes_around >> shift_to_low_bits) & 0x1Fu;
}

static int32_t make_identity(void) {
  pico_unique_board_id_t unique;
  pico_get_unique_board_id(&unique);
  char hex[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
  for(uint32_t i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++)
    snprintf(hex + 2 * i, 3, "%02x", unique.id[i]);

  const char* last_four = hex + sizeof hex - 1 - 4;
  for(uint32_t i = 0; i < 4; i++) {
    char digit = last_four[i];
    digit = hex_digit_to_upper(digit);
    wifi.device.unique_id_last_4_hex_upper[i] = digit;
  }
  wifi.device.unique_id_last_4_hex_upper[4] = 0;
  snprintf(wifi.device.ap_ssid, sizeof wifi.device.ap_ssid, "Scanner-%s",
           wifi.device.unique_id_last_4_hex_upper);
  wifi.device.kind = SC_SETUP_SELF_FLASHED;
  wifi.device.certificate_sha256_hex_or_empty[0] = 0;

  char seed[sizeof PASSWORD_SEED_PREFIX + sizeof hex];
  snprintf(seed, sizeof seed, "%s%s", PASSWORD_SEED_PREFIX, hex);
  pico_sha256_state_t hasher;
  const bool use_dma = false;
  if(pico_sha256_try_start(&hasher, SHA256_BIG_ENDIAN, use_dma) != PICO_OK) {
    return -1;
  }
  pico_sha256_update_blocking(&hasher, bytes_of_text(seed), strlen(seed));
  sha256_result_t digest;
  pico_sha256_finish(&hasher, &digest);

  static const char rfc4648_base32_lowercase[] =
    "abcdefghijklmnopqrstuvwxyz234567";
  for(uint32_t i = 0; i < AP_PASSWORD_LENGTH; i++) {
    wifi.ap_password[i] =
      rfc4648_base32_lowercase[base32_value_at(digest.bytes, i)];
  }
  wifi.ap_password[AP_PASSWORD_LENGTH] = 0;
  sc_pico_log("Wi-Fi: unique id %s", hex);
  return 0;
}

static struct netif* get_ap_interface(void) {
  return &cyw43_state.netif[CYW43_ITF_AP];
}

static struct netif* get_station_interface(void) {
  return &cyw43_state.netif[CYW43_ITF_STA];
}

static void configure_station_after_enable(void) {
  struct netif* station = get_station_interface();
  netif_set_hostname(station, wifi.device.ap_ssid);
  netif_set_default(station);
  cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
}

static void turn_interface_off_and_out_of_lwip(int interface) {
  if(interface == CYW43_ITF_AP) {
    cyw43_arch_disable_ap_mode();
  } else {
    cyw43_arch_disable_sta_mode();
  }
  cyw43_cb_tcpip_deinit(&cyw43_state, interface);
}

static void serve_the_portal_on(struct netif* ap) {
  sc_portal_config portal = {&wifi.setup, ip4_addr_get_u32(netif_ip4_addr(ap))};
  sc_portal_set(&portal);
}

static void stop_serving_the_portal(void) {
  sc_portal_config nothing_served = {NULL, 0};
  sc_portal_set(&nothing_served);
}

static void restart_station_without_address(void) {
  turn_interface_off_and_out_of_lwip(CYW43_ITF_STA);
  cyw43_arch_enable_sta_mode();
  configure_station_after_enable();
}

static void open_setup_ap(bool is_recovery) {
  if(wifi.is_ap_open) return;
  wifi.is_setup_ready =
    sc_setup_init(&wifi.setup, &wifi.flash, &wifi.radio, &wifi.device) == 0;
  if(wifi.is_setup_ready == false) {
    sc_pico_log("Wi-Fi: no data partition, the setup AP stays closed");
    return;
  }
  cyw43_arch_enable_ap_mode(wifi.device.ap_ssid, wifi.ap_password,
                            CYW43_AUTH_WPA2_AES_PSK);
  if(cyw43_state.itf_state & (1u << CYW43_ITF_STA)) {
    configure_station_after_enable();
  }
  struct netif* ap = get_ap_interface();
  bool is_dhcp_serving =
    sc_pico_dhcp_start(&ap_dhcp, ap, THE_AP_IS_THE_PHONES_ROUTER_AND_DNS) == 0;
  bool is_serving = is_dhcp_serving && sc_pico_dns_start(ap) == 0;
  serve_the_portal_on(ap);
  wifi.is_ap_open = true;
  wifi.is_ap_opened_for_recovery = is_recovery;
  wifi.is_portal_driving = false;
  sc_pico_log("Wi-Fi: setup AP %s open on %s%s", wifi.device.ap_ssid,
              ip4addr_ntoa(netif_ip4_addr(ap)),
              is_serving ? "" : ", but a server failed to start");
  uint8_t mac[6];
  cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_AP, mac);
  sc_pico_log("Wi-Fi: MAC %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1],
              mac[2], mac[3], mac[4], mac[5]);
}

static int32_t deauthenticate_phones(uint32_t* phones_told) {
  *phones_told = 0;
  int max_stations = 0;
  cyw43_wifi_ap_get_max_stas(&cyw43_state, &max_stations);
  if(max_stations <= 0) return 0;
  if(max_stations > DEAUTH_STATIONS_MAX) max_stations = DEAUTH_STATIONS_MAX;
  uint8_t macs[DEAUTH_STATIONS_MAX * MAC_BYTES];
  int stations = max_stations;
  cyw43_wifi_ap_get_stas(&cyw43_state, &stations, macs);
  int32_t answer = 0;
  for(int i = 0; i < stations && i < max_stations; i++) {
    uint8_t request[SCB_VAL_REASON_BYTES + MAC_BYTES] = {
      IEEE80211_REASON_DEAUTH_LEAVING, 0, 0, 0};
    memcpy(request + SCB_VAL_REASON_BYTES, macs + i * MAC_BYTES, MAC_BYTES);
    int result = cyw43_ioctl(&cyw43_state, IOCTL_SET_DEAUTH_FOR_REASON,
                             sizeof request, request, CYW43_ITF_AP);
    if(result == 0) {
      (*phones_told)++;
    } else {
      answer = -1;
    }
  }
  return answer;
}

static void close_setup_ap(void) {
  if(wifi.is_ap_open == false) return;
  uint32_t told = 0;
  int32_t deauthenticated = deauthenticate_phones(&told);
  sc_pico_log("Wi-Fi: told %u phone(s) the setup AP closes%s", (unsigned)told,
              deauthenticated == 0 ? "" : " (one refused)");
  if(told > 0) {
    uint32_t until_ms = sys_now() + DEAUTH_FRAMES_DRAIN_MS;
    while((int32_t)(until_ms - sys_now()) > 0) cyw43_arch_poll();
  }
  stop_serving_the_portal();
  sc_pico_dns_stop();
  sc_pico_dhcp_stop(&ap_dhcp);
  turn_interface_off_and_out_of_lwip(CYW43_ITF_AP);
  if(cyw43_state.itf_state & (1u << CYW43_ITF_STA))
    netif_set_default(get_station_interface());
  wifi.is_ap_open = false;
  wifi.is_ap_opened_for_recovery = false;
  wifi.is_portal_driving = false;
  sc_pico_log("Wi-Fi: setup AP closed");
}

static const scanned_network* find_scanned(const char* ssid) {
  for(uint32_t i = 0; i < wifi.scan_count; i++) {
    if(strcmp(wifi.last_scan[i].shown.ssid, ssid) == 0) {
      return &wifi.last_scan[i];
    }
  }
  return NULL;
}

static uint32_t choose_auth(const char* ssid, const char* psk) {
  if(psk[0] == 0) return CYW43_AUTH_OPEN;
  const scanned_network* seen = find_scanned(ssid);
  if(seen == NULL) return CYW43_AUTH_WPA2_AES_PSK;
  uint8_t bits = seen->cyw43_auth_mode_bits;
  if((bits & (CYW43_SCAN_AUTH_WPA | CYW43_SCAN_AUTH_RSN)) ==
     (CYW43_SCAN_AUTH_WPA | CYW43_SCAN_AUTH_RSN)) {
    return CYW43_AUTH_WPA2_MIXED_PSK;
  }
  if(bits & CYW43_SCAN_AUTH_RSN) return CYW43_AUTH_WPA2_AES_PSK;
  if(bits & CYW43_SCAN_AUTH_WPA) return CYW43_AUTH_WPA_TKIP_PSK;
  return CYW43_AUTH_WPA2_AES_PSK;
}

static void fail_station(sc_setup_reason reason) {
  wifi.phase = STATION_FAILED;
  wifi.failure = reason;
  cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
  sc_pico_log("Wi-Fi: join of \"%s\" failed (%s)", wifi.station_ssid,
              reason == SC_SETUP_REASON_PASSWORD     ? "password"
              : reason == SC_SETUP_REASON_NO_NETWORK ? "no network"
              : reason == SC_SETUP_REASON_NO_DHCP    ? "no DHCP lease"
              : reason == SC_SETUP_REASON_TIMEOUT    ? "timeout"
                                                     : "other");
}

static void start_station_join(const char* ssid, const char* psk) {
  restart_station_without_address();
  snprintf(wifi.station_ssid, sizeof wifi.station_ssid, "%s", ssid);
  wifi.phase = STATION_JOINING;
  wifi.failure = SC_SETUP_REASON_NONE;
  wifi.join_started_ms = sys_now();
  wifi.is_waiting_for_dhcp = false;
  int result = cyw43_arch_wifi_connect_async(ssid, psk[0] != 0 ? psk : NULL,
                                             choose_auth(ssid, psk));
  if(result != 0) {
    fail_station(SC_SETUP_REASON_OTHER);
    return;
  }
  sc_pico_log("Wi-Fi: joining \"%s\"", ssid);
}

static void poll_station(uint32_t now_ms) {
  if(wifi.phase != STATION_JOINING && wifi.phase != STATION_UP_WITH_ADDRESS) {
    return;
  }
  int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
  if(wifi.phase == STATION_UP_WITH_ADDRESS) {
    if(status == CYW43_LINK_UP) return;
    sc_pico_log("Wi-Fi: lost the link to \"%s\"", wifi.station_ssid);
    fail_station(SC_SETUP_REASON_OTHER);
    return;
  }
  switch(status) {
    case CYW43_LINK_UP:
      wifi.phase = STATION_UP_WITH_ADDRESS;
      sc_pico_log("Wi-Fi: joined \"%s\" as %s", wifi.station_ssid,
                  ip4addr_ntoa(netif_ip4_addr(get_station_interface())));
      return;
    case CYW43_LINK_NOIP:
      if(wifi.is_waiting_for_dhcp == false) {
        wifi.is_waiting_for_dhcp = true;
        wifi.associated_ms = now_ms;
      } else if(now_ms - wifi.associated_ms >=
                DHCP_LEASE_AFTER_ASSOCIATION_TIMEOUT_MS) {
        fail_station(SC_SETUP_REASON_NO_DHCP);
        return;
      }
      break;
    case CYW43_LINK_BADAUTH:
      fail_station(SC_SETUP_REASON_PASSWORD);
      return;
    case CYW43_LINK_NONET:
      fail_station(SC_SETUP_REASON_NO_NETWORK);
      return;
    case CYW43_LINK_FAIL:
    case CYW43_LINK_DOWN:
      fail_station(SC_SETUP_REASON_OTHER);
      return;
    default:
      break;
  }
  if(now_ms - wifi.join_started_ms >= JOIN_TIMEOUT_MS)
    fail_station(SC_SETUP_REASON_TIMEOUT);
}

static void manage_saved_networks(uint32_t now_ms) {
  if(wifi.is_setup_ready == false) return;
  if(sc_setup_has_network(&wifi.setup) == false) return;
  if(wifi.is_portal_driving) {
    if(wifi.is_ap_opened_for_recovery == false) return;
    if(now_ms - wifi.portal_request_ms < RECOVERY_PORTAL_QUIET_MS) return;
    wifi.is_portal_driving = false;
  }
  if(wifi.phase == STATION_UP_WITH_ADDRESS) {
    if(wifi.is_ap_open && wifi.is_ap_opened_for_recovery) close_setup_ap();
    wifi.next_saved_network_index = 0;
    wifi.is_pausing = false;
    return;
  }
  if(wifi.phase == STATION_JOINING) return;
  if(wifi.is_pausing) {
    uint32_t pause_ms = wifi.is_ap_open
                          ? SAVED_NETWORKS_RETRY_PAUSE_WITH_AP_OPEN_MS
                          : SAVED_NETWORKS_RETRY_PAUSE_MS;
    if(now_ms - wifi.pause_started_ms < pause_ms) return;
    wifi.is_pausing = false;
  }
  const sc_config* config = sc_setup_saved_config(&wifi.setup);
  if(config == NULL || config->network_count == 0) return;
  if(wifi.next_saved_network_index >= config->network_count) {
    if(wifi.is_ap_open == false) {
      sc_pico_log("Wi-Fi: no saved network reachable, opening the setup AP");
      open_setup_ap(true);
    }
    wifi.next_saved_network_index = 0;
    wifi.is_pausing = true;
    wifi.pause_started_ms = now_ms;
    return;
  }
  sc_config_network network_copied_as_the_join_may_reload_the_record =
    config->networks[wifi.next_saved_network_index];
  wifi.next_saved_network_index++;
  start_station_join(network_copied_as_the_join_may_reload_the_record.ssid,
                     network_copied_as_the_join_may_reload_the_record.psk);
  wipe_passphrase_copy(&network_copied_as_the_join_may_reload_the_record);
}

static void blank_hidden_network_ssid(char* ssid, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    if(ssid[i] == 0) {
      ssid[0] = 0;
      return;
    }
  }
}

static int on_scan_result(void* env, const cyw43_ev_scan_result_t* result) {
  (void)env;
  uint8_t bits = result->auth_mode;
  sc_setup_auth auth = SC_SETUP_AUTH_OPEN;
  if(bits & CYW43_SCAN_AUTH_RSN) {
    auth = SC_SETUP_AUTH_WPA2;
  } else if(bits & CYW43_SCAN_AUTH_WPA) {
    auth = SC_SETUP_AUTH_WPA;
  } else if(bits & CYW43_SCAN_AUTH_WEP) {
    return 0;
  }
  char ssid[SC_CONFIG_SSID_MAX + 1];
  uint32_t length = result->ssid_len;
  if(length > SC_CONFIG_SSID_MAX) length = SC_CONFIG_SSID_MAX;
  memcpy(ssid, result->ssid, length);
  ssid[length] = 0;
  blank_hidden_network_ssid(ssid, length);

  for(uint32_t i = 0; i < wifi.scan_count; i++) {
    scanned_network* known = &wifi.last_scan[i];
    if(strcmp(known->shown.ssid, ssid) != 0) continue;
    if(result->rssi > known->shown.rssi_dbm) {
      known->shown.rssi_dbm = result->rssi;
      known->shown.auth = auth;
      known->cyw43_auth_mode_bits = bits;
    }
    return 0;
  }
  if(wifi.scan_count >= SCAN_MAX) return 0;
  scanned_network* added = &wifi.last_scan[wifi.scan_count++];
  memcpy(added->shown.ssid, ssid, sizeof ssid);
  added->shown.rssi_dbm = result->rssi;
  added->shown.auth = auth;
  added->cyw43_auth_mode_bits = bits;
  return 0;
}

static int32_t radio_scan_start(void* ctx) {
  (void)ctx;
  if(wifi.deferred.is_scan_requested || wifi.is_scan_running) return -1;
  wifi.deferred.is_scan_requested = true;
  wifi.is_portal_driving = true;
  wifi.portal_request_ms = sys_now();
  return 0;
}

static int32_t radio_scan_results(void* ctx, sc_setup_network* out,
                                  uint32_t capacity, bool* is_busy) {
  (void)ctx;
  *is_busy = wifi.deferred.is_scan_requested || wifi.is_scan_running;
  uint32_t count_at_most_scan_max =
    wifi.scan_count < capacity ? wifi.scan_count : capacity;
  for(uint32_t i = 0; i < count_at_most_scan_max; i++)
    out[i] = wifi.last_scan[i].shown;
  return (int32_t)count_at_most_scan_max;
}

static int32_t radio_join_start(void* ctx, const char* ssid, const char* psk) {
  (void)ctx;
  sc_config_network* target = &wifi.deferred.join_target;
  if(wifi.deferred.is_join_requested) return -1;
  snprintf(target->ssid, sizeof target->ssid, "%s", ssid);
  snprintf(target->psk, sizeof target->psk, "%s", psk);
  wifi.deferred.is_join_requested = true;
  wifi.is_portal_driving = true;
  wifi.portal_request_ms = sys_now();
  wifi.phase = STATION_JOINING;
  wifi.failure = SC_SETUP_REASON_NONE;
  return 0;
}

static sc_setup_join radio_join_poll(void* ctx, sc_setup_reason* reason,
                                     uint8_t ipv4[4]) {
  (void)ctx;
  switch(wifi.phase) {
    case STATION_JOINING:
      return SC_SETUP_JOIN_BUSY;
    case STATION_UP_WITH_ADDRESS: {
      const ip4_addr_t* address = netif_ip4_addr(get_station_interface());
      memcpy(ipv4, &address->addr, 4);
      return SC_SETUP_JOIN_CONNECTED;
    }
    case STATION_FAILED:
      *reason = wifi.failure;
      return SC_SETUP_JOIN_FAILED;
    case STATION_IDLE:
      break;
  }
  *reason = SC_SETUP_REASON_OTHER;
  return SC_SETUP_JOIN_FAILED;
}

static void radio_ap_close(void* ctx) {
  (void)ctx;
  wifi.deferred.is_ap_close_requested = true;
}

static int32_t radio_fill_random(void* ctx, uint8_t* out, uint32_t length) {
  (void)ctx;
  for(uint32_t i = 0; i < length; i += 4) {
    uint32_t word = get_rand_32();
    uint32_t left = length - i;
    memcpy(out + i, &word, left < 4 ? left : 4);
  }
  return 0;
}

static bool take_before_cyw43_reenters_the_portal(bool* is_requested) {
  bool was_requested = *is_requested;
  *is_requested = false;
  return was_requested;
}

static bool take_join_before_cyw43_reenters_the_portal(
  sc_config_network* target) {
  if(take_before_cyw43_reenters_the_portal(&wifi.deferred.is_join_requested) ==
     false) {
    return false;
  }
  *target = wifi.deferred.join_target;
  wipe_passphrase_copy(&wifi.deferred.join_target);
  return true;
}

static void carry_out_requests_outside_lwip_callbacks(void) {
  if(take_before_cyw43_reenters_the_portal(
       &wifi.deferred.is_ap_close_requested)) {
    close_setup_ap();
  }
  sc_config_network target;
  if(take_join_before_cyw43_reenters_the_portal(&target)) {
    start_station_join(target.ssid, target.psk);
    wipe_passphrase_copy(&target);
  }
  if(take_before_cyw43_reenters_the_portal(&wifi.deferred.is_scan_requested)) {
    wifi.scan_count = 0;
    wifi.is_scan_running = true;
    cyw43_wifi_scan_options_t options;
    memset(&options, 0, sizeof options);
    int result = cyw43_wifi_scan(&cyw43_state, &options, NULL, on_scan_result);
    if(result != 0) {
      wifi.is_scan_running = false;
      sc_pico_log("Wi-Fi: scan refused (%d)", result);
    }
  }
  if(wifi.is_scan_running && cyw43_wifi_scan_active(&cyw43_state) == false) {
    wifi.is_scan_running = false;
    sc_pico_log("Wi-Fi: scan found %u networks", (unsigned)wifi.scan_count);
  }
}

static bool __no_inline_not_in_flash_func(is_bootsel_pressed)(void) {
  const uint32_t chip_select_index = 1;
  uint32_t saved = save_and_disable_interrupts();
  hw_write_masked(&ioqspi_hw->io[chip_select_index].ctrl,
                  GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                  IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
  for(volatile uint32_t i = 0; i < BOOTSEL_SETTLE_LOOPS; i++) {
  }
  bool is_pressed = (sio_hw->gpio_hi_in & SIO_GPIO_HI_IN_QSPI_CSN_BITS) == 0;
  hw_write_masked(&ioqspi_hw->io[chip_select_index].ctrl,
                  GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                  IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
  restore_interrupts(saved);
  return is_pressed;
}

static void __no_inline_not_in_flash_func(read_bootsel)(void* is_pressed) {
  *(bool*)is_pressed = is_bootsel_pressed();
}

static bool is_bootsel_down(void) {
  bool is_pressed = false;
  int result = sc_pico_flash_run_with_no_flash_reads(read_bootsel, &is_pressed);
  return result == PICO_OK && is_pressed;
}

static void poll_network_reset_button(uint32_t now_ms) {
  if(wifi.is_network_reset_done) return;
  if(now_ms - wifi.boot_ms >
     NETWORK_RESET_WINDOW_AFTER_BOOT_MS + NETWORK_RESET_BOOTSEL_HOLD_MS) {
    return;
  }
  if(is_bootsel_down() == false) {
    wifi.is_bootsel_timed = false;
    return;
  }
  if(wifi.is_bootsel_timed == false) {
    wifi.is_bootsel_timed = true;
    wifi.bootsel_since_ms = now_ms;
    sc_pico_log("Wi-Fi: BOOTSEL down, hold %u s for a network reset",
                (unsigned)(NETWORK_RESET_BOOTSEL_HOLD_MS / 1000u));
    return;
  }
  if(now_ms - wifi.bootsel_since_ms < NETWORK_RESET_BOOTSEL_HOLD_MS) return;
  wifi.is_network_reset_done = true;
  if(sc_config_wipe(&wifi.flash) != 0) {
    sc_pico_log("Wi-Fi: network reset failed (flash)");
    return;
  }
  sc_pico_log("Wi-Fi: network reset: saved networks wiped");
  close_setup_ap();
  wifi.phase = STATION_IDLE;
  restart_station_without_address();
  open_setup_ap(false);
}

void sc_pico_wifi_setup(void) {
  memset(&wifi, 0, sizeof wifi);
  if(cyw43_arch_init() != 0) {
    sc_pico_log("Wi-Fi: the CYW43 driver did not start, Wi-Fi off");
    return;
  }
  wifi.is_enabled = true;
  wifi.boot_ms = sys_now();
  if(make_identity() != 0) {
    sc_pico_log("Wi-Fi: SHA-256 block busy, no AP password");
    wifi.is_enabled = false;
    return;
  }
  sc_pico_log("Wi-Fi: device %s, AP SSID %s, password %s",
              wifi.device.unique_id_last_4_hex_upper, wifi.device.ap_ssid,
              wifi.ap_password);
  sc_pico_log("Wi-Fi: QR WIFI:S:%s;T:WPA;P:%s;;", wifi.device.ap_ssid,
              wifi.ap_password);

  if(sc_pico_flash_open_data_partition(&wifi.flash) != 0)
    sc_pico_log("Wi-Fi: flash below 4 MB, no data partition");

  wifi.radio.scan_start = radio_scan_start;
  wifi.radio.scan_results = radio_scan_results;
  wifi.radio.join_start = radio_join_start;
  wifi.radio.join_poll = radio_join_poll;
  wifi.radio.ap_close = radio_ap_close;
  wifi.radio.fill_random = radio_fill_random;
  wifi.radio.ctx = NULL;
  wifi.is_setup_ready =
    sc_setup_init(&wifi.setup, &wifi.flash, &wifi.radio, &wifi.device) == 0;

  cyw43_arch_enable_sta_mode();
  if((cyw43_state.itf_state & (1u << CYW43_ITF_STA)) == 0) {
    sc_pico_log("Wi-Fi: the CYW43 did not start, Wi-Fi off");
    wifi.is_enabled = false;
    return;
  }
  configure_station_after_enable();
  if(wifi.is_setup_ready && sc_setup_has_network(&wifi.setup)) {
    const sc_config* config = sc_setup_saved_config(&wifi.setup);
    sc_pico_log("Wi-Fi: %u saved network(s), joining as a station",
                (unsigned)config->network_count);
    manage_saved_networks(wifi.boot_ms);
    return;
  }
  sc_pico_log("Wi-Fi: no saved network, starting the setup AP");
  open_setup_ap(false);
}

void sc_pico_wifi_poll_network(void) {
  if(wifi.is_enabled == false) return;
  cyw43_arch_poll();
}

static void poll_setup_then_carry_out_what_it_asked(uint32_t now_ms) {
  if(wifi.is_setup_ready) sc_setup_poll(&wifi.setup, now_ms);
  carry_out_requests_outside_lwip_callbacks();
}

void sc_pico_wifi_poll_outside_commands(void) {
  if(wifi.is_enabled == false) return;
  carry_out_requests_outside_lwip_callbacks();
  uint32_t now_ms = sys_now();
  if(now_ms - wifi.last_poll_ms < SETUP_POLL_PERIOD_MS) return;
  wifi.last_poll_ms = now_ms;
  poll_station(now_ms);
  poll_setup_then_carry_out_what_it_asked(now_ms);
  manage_saved_networks(now_ms);
  poll_network_reset_button(now_ms);
}

bool sc_pico_wifi_is_on(void) { return wifi.is_enabled; }

struct netif* sc_pico_wifi_addressed_station_or_null(void) {
  if(wifi.is_enabled == false || wifi.phase != STATION_UP_WITH_ADDRESS) {
    return NULL;
  }
  return get_station_interface();
}
