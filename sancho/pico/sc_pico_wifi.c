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
#include "sc_setup.h"

/* the module's own work runs this often (sc_setup_poll wants ~100 ms) */
#define POLL_INTERVAL_MS 100
/* phones told at most when the setup AP closes (the CYW43's AP takes a
 * handful) */
#define DEAUTH_PHONES_MAX 8
/* 802.11 reason 3: deauthenticated because the sender (the AP) leaves */
#define DEAUTH_REASON_AP_LEAVING 3
/* WLC_SCB_DEAUTHENTICATE_FOR_REASON (201) as cyw43_ioctl's SET command */
#define IOCTL_SET_DEAUTH_FOR_REASON ((201u << 1) | 1u)
/* time the deauthentication frames get to leave before the AP goes down */
#define DEAUTH_SEND_MS 50
/* a join that has not given an address by then failed ("timeout") */
#define JOIN_TIMEOUT_MS 20000
/* associated, but no DHCP lease this long after: "no_dhcp" */
#define DHCP_TIMEOUT_MS 10000
/* the saved networks all failed: wait this long before the next round;
 * longer while the setup AP is open, since each join attempt scans
 * every channel and the AP's clients lose it meanwhile */
#define RETRY_PAUSE_MS 10000
#define RETRY_PAUSE_WITH_AP_MS 60000
/* a portal on the recovery AP left alone this long hands the station
 * back to the saved-network retries */
#define PORTAL_QUIET_MS (5u * 60u * 1000u)
/* factory reset: BOOTSEL held this long, within the first
 * FACTORY_RESET_WINDOW_MS after power-up (held while power comes on,
 * the boot ROM takes the button for USB boot instead) */
#define FACTORY_RESET_HOLD_MS 5000
#define FACTORY_RESET_WINDOW_MS 30000
/* the AP password's characters (plan S5) */
#define AP_PASSWORD_LENGTH 10
/* "sancho-ap:" and the unique id's 16 hex digits */
#define PASSWORD_SEED_PREFIX "sancho-ap:"
/* the most networks one scan keeps (one entry per SSID) */
#define SCAN_MAX SC_SETUP_SCAN_MAX
/* cyw43's scan auth_mode bits (cyw43_ll.c: WEP 1, WPA 2, WPA2/RSN 4) */
#define SCAN_AUTH_WEP 1u
#define SCAN_AUTH_WPA 2u
#define SCAN_AUTH_RSN 4u

/* Where the station is. */
typedef enum station_phase {
  /* not joining, not joined */
  STATION_IDLE,
  /* associating, or waiting for DHCP */
  STATION_JOINING,
  /* joined with an address */
  STATION_UP,
  /* the last join failed or the link was lost; failure says why */
  STATION_FAILED
} station_phase;

/* One network the last scan saw, with what a join needs to know. */
typedef struct scanned_network {
  /* as the portal sees it */
  sc_setup_network shown;
  /* cyw43's auth_mode bits, to pick the join's security */
  uint8_t auth_bits;
} scanned_network;

/* Everything this module keeps. One instance: the radio is one. */
typedef struct wifi_state {
  /* false on a board without the CYW43: every call returns at once */
  bool is_enabled;
  sc_flash flash;
  sc_setup setup;
  /* false when sc_setup_init failed (no data partition): no portal */
  bool is_setup_ready;
  sc_setup_device device;
  sc_setup_radio radio;
  char ap_password[AP_PASSWORD_LENGTH + 1];
  /* the setup AP: up, and whether it opened because the saved networks
   * stayed out of reach (it closes again once one is back) */
  bool is_ap_open;
  bool is_recovery_ap;
  /* sc_setup's requests, carried out by the next poll (never inside an
   * lwIP callback, where cyw43 may be in the middle of a transfer) */
  bool is_scan_requested;
  bool is_join_requested;
  bool is_ap_close_requested;
  sc_config_network join_target;
  /* the last scan, one entry per SSID */
  scanned_network scan[SCAN_MAX];
  uint32_t scan_count;
  bool is_scan_running;
  /* the station's join */
  station_phase phase;
  sc_setup_reason failure;
  char station_ssid[SC_CONFIG_SSID_MAX + 1];
  uint32_t join_started_ms;
  bool is_waiting_for_dhcp;
  uint32_t associated_ms;
  /* true once the portal asked for a scan or join: the saved-network
   * retries leave the station alone until the AP closes, or the portal
   * has been quiet for PORTAL_QUIET_MS */
  bool is_portal_driving;
  uint32_t portal_request_ms;
  /* the saved networks: which one is next, and when the pause after a
   * failed round started */
  uint32_t saved_next;
  bool is_pausing;
  uint32_t pause_started_ms;
  /* timers */
  uint32_t boot_ms;
  uint32_t last_poll_ms;
  bool is_bootsel_timed;
  uint32_t bootsel_since_ms;
  bool is_factory_reset_done;
} wifi_state;

static wifi_state wifi;

/* ---- identity (plan S5) ------------------------------------------- */

/* Fills device id, AP SSID and AP password from the RP2350's unique
 * id. Returns 0, or -1 (the SHA-256 block was busy). */
static int32_t make_identity(void) {
  pico_unique_board_id_t unique;
  pico_get_unique_board_id(&unique);
  char hex[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
  for(uint32_t i = 0; i < PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++)
    snprintf(hex + 2 * i, 3, "%02x", unique.id[i]);

  /* the id: the last 4 hex digits, upper case */
  const char* last_four = hex + sizeof hex - 1 - 4;
  for(uint32_t i = 0; i < 4; i++) {
    char digit = last_four[i];
    /* 'a'..'f' to 'A'..'F': lower case is 32 above upper case */
    if(digit >= 'a' && digit <= 'f') digit = (char)(digit - 32);
    wifi.device.id[i] = digit;
  }
  wifi.device.id[4] = 0;
  snprintf(wifi.device.ap_ssid, sizeof wifi.device.ap_ssid, "Sancho-%s",
           wifi.device.id);
  wifi.device.kind = SC_SETUP_SELF_FLASHED;
  wifi.device.fingerprint[0] = 0;

  /* the password: sha256("sancho-ap:" + hex), lower-case base32
   * (RFC 4648), first 10 characters */
  char seed[sizeof PASSWORD_SEED_PREFIX + sizeof hex];
  snprintf(seed, sizeof seed, "%s%s", PASSWORD_SEED_PREFIX, hex);
  pico_sha256_state_t hasher;
  /* false: no DMA channel, the CPU feeds the block (26 bytes) */
  if(pico_sha256_try_start(&hasher, SHA256_BIG_ENDIAN, false) != PICO_OK)
    return -1;
  /* safe: char to uint8_t keeps the bytes as they are */
  pico_sha256_update_blocking(&hasher, (const uint8_t*)seed, strlen(seed));
  sha256_result_t digest;
  pico_sha256_finish(&hasher, &digest);

  static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
  for(uint32_t i = 0; i < AP_PASSWORD_LENGTH; i++) {
    /* character i is bits 5i..5i+4 of the digest, most significant
     * first: take the two bytes around them, shift the five down */
    uint32_t bit = 5 * i;
    uint32_t pair =
      ((uint32_t)digest.bytes[bit / 8] << 8) | digest.bytes[bit / 8 + 1];
    uint32_t value = (pair >> (11 - bit % 8)) & 0x1Fu;
    wifi.ap_password[i] = alphabet[value];
  }
  wifi.ap_password[AP_PASSWORD_LENGTH] = 0;
  /* the label tool (and anyone checking S5) needs the whole id */
  sc_pico_log("Wi-Fi: unique id %s", hex);
  return 0;
}

/* ---- the setup AP -------------------------------------------------- */

static struct netif* get_ap_interface(void) {
  return &cyw43_state.netif[CYW43_ITF_AP];
}

static struct netif* get_station_interface(void) {
  return &cyw43_state.netif[CYW43_ITF_STA];
}

/* The station's interface, freshly made: name, no power saving, the
 * default route. Needed after every enable (cyw43 makes the netif
 * anew and names it "PicoW"). */
static void configure_station(void) {
  struct netif* station = get_station_interface();
  netif_set_hostname(station, wifi.device.ap_ssid);
  netif_set_default(station);
  /* the scanner's data streams through here: no power-save naps */
  cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
}

static void open_setup_ap(bool is_recovery) {
  if(wifi.is_ap_open) return;
  /* a fresh portal: idle, the record as it is on flash now */
  wifi.is_setup_ready =
    sc_setup_init(&wifi.setup, &wifi.flash, &wifi.radio, &wifi.device) == 0;
  if(wifi.is_setup_ready == false) {
    sc_pico_log("Wi-Fi: no data partition, the setup AP stays closed");
    return;
  }
  cyw43_arch_enable_ap_mode(wifi.device.ap_ssid, wifi.ap_password,
                            CYW43_AUTH_WPA2_AES_PSK);
  /* the station (if any) keeps the default route; the AP's /24 is
   * reached directly */
  if(cyw43_state.itf_state & (1u << CYW43_ITF_STA)) configure_station();
  struct netif* ap = get_ap_interface();
  bool is_serving = sc_pico_dhcp_start(ap) == 0 &&
                    sc_pico_dns_start(ap) == 0 &&
                    sc_pico_http_start(ap, &wifi.setup) == 0;
  wifi.is_ap_open = true;
  wifi.is_recovery_ap = is_recovery;
  wifi.is_portal_driving = false;
  sc_pico_log("Wi-Fi: setup AP %s open on %s%s", wifi.device.ap_ssid,
              ip4addr_ntoa(netif_ip4_addr(ap)),
              is_serving ? "" : ", but a server failed to start");
  /* the CYW43's MAC from its OTP (the SDK's default; never build with
   * CYW43_USE_OTP_MAC=0): an all-zero one is a BSSID no phone lists */
  uint8_t mac[6];
  cyw43_wifi_get_mac(&cyw43_state, CYW43_ITF_AP, mac);
  sc_pico_log("Wi-Fi: MAC %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1],
              mac[2], mac[3], mac[4], mac[5]);
}

/* Tells every phone still on the setup AP that it is off it (a
 * deauthentication, reason 3: the AP is leaving), so the phone drops it
 * at once instead of after missing beacons for a while. 0 when every
 * phone was told, -1 if one was not; the count told in told. */
static int32_t deauthenticate_phones(uint32_t* told) {
  *told = 0;
  int max_stations = 0;
  cyw43_wifi_ap_get_max_stas(&cyw43_state, &max_stations);
  if(max_stations <= 0) return 0;
  if(max_stations > DEAUTH_PHONES_MAX) max_stations = DEAUTH_PHONES_MAX;
  uint8_t macs[DEAUTH_PHONES_MAX * 6];
  int stations = max_stations;
  cyw43_wifi_ap_get_stas(&cyw43_state, &stations, macs);
  int32_t answer = 0;
  for(int i = 0; i < stations && i < max_stations; i++) {
    /* scb_val_t: the reason (little-endian), then the station's MAC */
    uint8_t request[4 + 6] = {DEAUTH_REASON_AP_LEAVING, 0, 0, 0};
    memcpy(request + 4, macs + i * 6, 6);
    int result = cyw43_ioctl(&cyw43_state, IOCTL_SET_DEAUTH_FOR_REASON,
                             sizeof request, request, CYW43_ITF_AP);
    if(result == 0) {
      (*told)++;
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
  /* the frames leave before the AP goes down */
  if(told > 0) {
    uint32_t until_ms = sys_now() + DEAUTH_SEND_MS;
    while((int32_t)(until_ms - sys_now()) > 0) cyw43_arch_poll();
  }
  sc_pico_http_stop();
  sc_pico_dns_stop();
  sc_pico_dhcp_stop();
  cyw43_arch_disable_ap_mode();
  /* cyw43_arch_disable_ap_mode leaves the AP's netif in lwIP's list,
   * still claiming 192.168.4.0/24: take it out */
  cyw43_cb_tcpip_deinit(&cyw43_state, CYW43_ITF_AP);
  if(cyw43_state.itf_state & (1u << CYW43_ITF_STA))
    netif_set_default(get_station_interface());
  wifi.is_ap_open = false;
  wifi.is_recovery_ap = false;
  wifi.is_portal_driving = false;
  sc_pico_log("Wi-Fi: setup AP closed");
}

/* ---- the station --------------------------------------------------- */

/* the scan entry for ssid, or NULL */
static const scanned_network* find_scanned(const char* ssid) {
  for(uint32_t i = 0; i < wifi.scan_count; i++) {
    if(strcmp(wifi.scan[i].shown.ssid, ssid) == 0) return &wifi.scan[i];
  }
  return NULL;
}

/* The security to join with. cyw43 needs it named; the scan tells us
 * what the network offers. An RSN network (WPA2, or WPA2/WPA3
 * transition) joins as WPA2-PSK: cyw43's "WPA3/WPA2" mode is SAE only
 * on a station, so it would fail on plain WPA2 routers. A WPA3-only
 * network cannot be told apart in the scan and will fail. */
static uint32_t choose_auth(const char* ssid, const char* psk) {
  if(psk[0] == 0) return CYW43_AUTH_OPEN;
  const scanned_network* seen = find_scanned(ssid);
  if(seen == NULL) return CYW43_AUTH_WPA2_AES_PSK;
  uint8_t bits = seen->auth_bits;
  if((bits & (SCAN_AUTH_WPA | SCAN_AUTH_RSN)) ==
     (SCAN_AUTH_WPA | SCAN_AUTH_RSN))
    return CYW43_AUTH_WPA2_MIXED_PSK;
  if(bits & SCAN_AUTH_RSN) return CYW43_AUTH_WPA2_AES_PSK;
  if(bits & SCAN_AUTH_WPA) return CYW43_AUTH_WPA_TKIP_PSK;
  return CYW43_AUTH_WPA2_AES_PSK;
}

static void fail_station(sc_setup_reason reason) {
  wifi.phase = STATION_FAILED;
  wifi.failure = reason;
  /* stop the chip's own attempts */
  cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
  sc_pico_log("Wi-Fi: join of \"%s\" failed (%s)", wifi.station_ssid,
              reason == SC_SETUP_REASON_PASSWORD     ? "password"
              : reason == SC_SETUP_REASON_NO_NETWORK ? "no network"
              : reason == SC_SETUP_REASON_NO_DHCP    ? "no DHCP lease"
              : reason == SC_SETUP_REASON_TIMEOUT    ? "timeout"
                                                     : "other");
}

/* Starts joining ssid with psk ("" = open) as a station; the AP, if
 * open, stays up (the CYW43 moves it to the network's channel). */
static void start_station_join(const char* ssid, const char* psk) {
  /* A fresh station interface: a new join must not show the last
   * network's address as its own before DHCP has run. */
  cyw43_arch_disable_sta_mode();
  cyw43_arch_enable_sta_mode();
  configure_station();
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

/* What cyw43 says about the station, folded into wifi.phase. */
static void poll_station(uint32_t now_ms) {
  if(wifi.phase != STATION_JOINING && wifi.phase != STATION_UP) return;
  int status = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
  if(wifi.phase == STATION_UP) {
    if(status == CYW43_LINK_UP) return;
    sc_pico_log("Wi-Fi: lost the link to \"%s\"", wifi.station_ssid);
    fail_station(SC_SETUP_REASON_OTHER);
    return;
  }
  switch(status) {
    case CYW43_LINK_UP:
      wifi.phase = STATION_UP;
      sc_pico_log("Wi-Fi: joined \"%s\" as %s", wifi.station_ssid,
                  ip4addr_ntoa(netif_ip4_addr(get_station_interface())));
      return;
    case CYW43_LINK_NOIP:
      /* associated: DHCP has DHCP_TIMEOUT_MS from here */
      if(wifi.is_waiting_for_dhcp == false) {
        wifi.is_waiting_for_dhcp = true;
        wifi.associated_ms = now_ms;
      } else if(now_ms - wifi.associated_ms >= DHCP_TIMEOUT_MS) {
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
      /* CYW43_LINK_JOIN: still associating */
      break;
  }
  if(now_ms - wifi.join_started_ms >= JOIN_TIMEOUT_MS)
    fail_station(SC_SETUP_REASON_TIMEOUT);
}

/* The saved networks, newest first, one at a time; a pause after each
 * round. A round in which none came up (not found, refused, no address,
 * or the link dropped and the retry failed) opens the setup AP, so a
 * unit that is on no network can always be reached; the retries go on
 * beside it and the AP closes once one comes up. Hands off while the
 * portal drives. */
static void manage_saved_networks(uint32_t now_ms) {
  if(wifi.is_setup_ready == false) return;
  if(sc_setup_has_network(&wifi.setup) == false) return;
  if(wifi.is_portal_driving) {
    /* a portal left alone on the recovery AP gives the station back */
    if(wifi.is_recovery_ap == false) return;
    if(now_ms - wifi.portal_request_ms < PORTAL_QUIET_MS) return;
    wifi.is_portal_driving = false;
  }
  if(wifi.phase == STATION_UP) {
    if(wifi.is_ap_open && wifi.is_recovery_ap) close_setup_ap();
    wifi.saved_next = 0;
    wifi.is_pausing = false;
    return;
  }
  if(wifi.phase == STATION_JOINING) return;
  if(wifi.is_pausing) {
    uint32_t pause_ms =
      wifi.is_ap_open ? RETRY_PAUSE_WITH_AP_MS : RETRY_PAUSE_MS;
    if(now_ms - wifi.pause_started_ms < pause_ms) return;
    wifi.is_pausing = false;
  }
  const sc_config* config = sc_setup_saved_config(&wifi.setup);
  if(config == NULL || config->network_count == 0) return;
  if(wifi.saved_next >= config->network_count) {
    /* every saved network failed this round: on no network, so the
     * setup AP opens */
    if(wifi.is_ap_open == false) {
      sc_pico_log("Wi-Fi: no saved network reachable, opening the setup AP");
      open_setup_ap(true);
    }
    wifi.saved_next = 0;
    wifi.is_pausing = true;
    wifi.pause_started_ms = now_ms;
    return;
  }
  /* a copy: the record may be re-read while the join starts */
  sc_config_network network = config->networks[wifi.saved_next];
  wifi.saved_next++;
  start_station_join(network.ssid, network.psk);
  memset(&network, 0, sizeof network);
}

/* ---- sc_setup's radio (plan S3) ------------------------------------ */

/* cyw43 calls this for every beacon or probe answer a scan hears, the
 * same network many times: keep one entry per SSID, its strongest. */
static int on_scan_result(void* env, const cyw43_ev_scan_result_t* result) {
  (void)env;
  uint8_t bits = result->auth_mode;
  sc_setup_auth auth = SC_SETUP_AUTH_OPEN;
  if(bits & SCAN_AUTH_RSN) {
    auth = SC_SETUP_AUTH_WPA2;
  } else if(bits & SCAN_AUTH_WPA) {
    auth = SC_SETUP_AUTH_WPA;
  } else if(bits & SCAN_AUTH_WEP) {
    /* WEP: no portal word for it, and cyw43 cannot join it */
    return 0;
  }
  char ssid[SC_CONFIG_SSID_MAX + 1];
  uint32_t length = result->ssid_len;
  if(length > SC_CONFIG_SSID_MAX) length = SC_CONFIG_SSID_MAX;
  memcpy(ssid, result->ssid, length);
  ssid[length] = 0;
  /* a hidden network sends its SSID as NUL bytes: "" (sc_setup drops
   * those) */
  for(uint32_t i = 0; i < length; i++) {
    if(ssid[i] == 0) {
      ssid[0] = 0;
      break;
    }
  }

  for(uint32_t i = 0; i < wifi.scan_count; i++) {
    scanned_network* known = &wifi.scan[i];
    if(strcmp(known->shown.ssid, ssid) != 0) continue;
    if(result->rssi > known->shown.rssi) {
      known->shown.rssi = result->rssi;
      known->shown.auth = auth;
      known->auth_bits = bits;
    }
    return 0;
  }
  if(wifi.scan_count >= SCAN_MAX) return 0;
  scanned_network* added = &wifi.scan[wifi.scan_count++];
  memcpy(added->shown.ssid, ssid, sizeof ssid);
  added->shown.rssi = result->rssi;
  added->shown.auth = auth;
  added->auth_bits = bits;
  return 0;
}

static int32_t radio_scan_start(void* ctx) {
  (void)ctx;
  if(wifi.is_scan_requested || wifi.is_scan_running) return -1;
  wifi.is_scan_requested = true;
  wifi.is_portal_driving = true;
  wifi.portal_request_ms = sys_now();
  return 0;
}

static int32_t radio_scan_results(void* ctx, sc_setup_network* out,
                                  uint32_t capacity, bool* is_busy) {
  (void)ctx;
  *is_busy = wifi.is_scan_requested || wifi.is_scan_running;
  uint32_t count = wifi.scan_count < capacity ? wifi.scan_count : capacity;
  for(uint32_t i = 0; i < count; i++) out[i] = wifi.scan[i].shown;
  /* safe: count is at most SCAN_MAX */
  return (int32_t)count;
}

static int32_t radio_join_start(void* ctx, const char* ssid, const char* psk) {
  (void)ctx;
  if(wifi.is_join_requested) return -1;
  snprintf(wifi.join_target.ssid, sizeof wifi.join_target.ssid, "%s", ssid);
  snprintf(wifi.join_target.psk, sizeof wifi.join_target.psk, "%s", psk);
  wifi.is_join_requested = true;
  wifi.is_portal_driving = true;
  wifi.portal_request_ms = sys_now();
  /* busy from now on, even before the poll starts it */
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
    case STATION_UP: {
      /* lwIP keeps the address in network order: a.b.c.d byte by byte */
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
  wifi.is_ap_close_requested = true;
}

static int32_t radio_fill_random(void* ctx, uint8_t* out, uint32_t length) {
  (void)ctx;
  /* pico_rand: the RP2350's TRNG mixed with other entropy */
  for(uint32_t i = 0; i < length; i += 4) {
    uint32_t word = get_rand_32();
    uint32_t left = length - i;
    memcpy(out + i, &word, left < 4 ? left : 4);
  }
  return 0;
}

/* sc_setup's requests, now that no lwIP callback is running */
static void carry_out_requests(void) {
  if(wifi.is_ap_close_requested) {
    wifi.is_ap_close_requested = false;
    close_setup_ap();
  }
  /* cyw43 calls below may run lwIP, and so the portal, which may ask
   * again: each request is taken (copied, flag cleared) before it runs */
  if(wifi.is_join_requested) {
    sc_config_network target = wifi.join_target;
    memset(&wifi.join_target, 0, sizeof wifi.join_target);
    wifi.is_join_requested = false;
    start_station_join(target.ssid, target.psk);
    /* the passphrase stays only in sc_setup (until done saves it) */
    memset(&target, 0, sizeof target);
  }
  if(wifi.is_scan_requested) {
    wifi.is_scan_requested = false;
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

/* ---- factory reset (BOOTSEL) --------------------------------------- */

/* BOOTSEL is the flash chip's select line, not a GPIO: let go of the
 * line, read it, drive it again. Runs from RAM with interrupts off,
 * since no code can come from flash meanwhile (pico-examples'
 * picoboard/button does the same). */
static bool __no_inline_not_in_flash_func(is_bootsel_pressed)(void) {
  const uint32_t chip_select_index = 1;
  uint32_t saved = save_and_disable_interrupts();
  hw_write_masked(&ioqspi_hw->io[chip_select_index].ctrl,
                  GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                  IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
  /* let the line settle on the button's pull */
  for(volatile uint32_t i = 0; i < 1000; i++) {
  }
  /* the button pulls the line low */
  bool is_pressed = (sio_hw->gpio_hi_in & SIO_GPIO_HI_IN_QSPI_CSN_BITS) == 0;
  hw_write_masked(&ioqspi_hw->io[chip_select_index].ctrl,
                  GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                  IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
  restore_interrupts(saved);
  return is_pressed;
}

/* is_bootsel_pressed with the other core paused: it runs from flash,
 * and no code can come from flash while the line is let go (the server
 * firmware's executor on core 1). sc_pico_flash_safely does what the
 * flash writes do: core 1 waits in RAM meanwhile. */
static void __no_inline_not_in_flash_func(read_bootsel)(void* is_pressed) {
  *(bool*)is_pressed = is_bootsel_pressed();
}

static bool is_bootsel_down(void) {
  bool is_pressed = false;
  int result = sc_pico_flash_safely(read_bootsel, &is_pressed);
  return result == PICO_OK && is_pressed;
}

/* BOOTSEL held FACTORY_RESET_HOLD_MS early after power-up: the network
 * section is wiped and the setup AP opens. No reboot: with the button
 * still down the boot ROM would start USB boot instead. */
static void poll_factory_reset(uint32_t now_ms) {
  if(wifi.is_factory_reset_done) return;
  if(now_ms - wifi.boot_ms > FACTORY_RESET_WINDOW_MS + FACTORY_RESET_HOLD_MS)
    return;
  if(is_bootsel_down() == false) {
    wifi.is_bootsel_timed = false;
    return;
  }
  if(wifi.is_bootsel_timed == false) {
    wifi.is_bootsel_timed = true;
    wifi.bootsel_since_ms = now_ms;
    sc_pico_log("Wi-Fi: BOOTSEL down, hold %u s for a network reset",
                (unsigned)(FACTORY_RESET_HOLD_MS / 1000u));
    return;
  }
  if(now_ms - wifi.bootsel_since_ms < FACTORY_RESET_HOLD_MS) return;
  wifi.is_factory_reset_done = true;
  if(sc_config_wipe(&wifi.flash) != 0) {
    sc_pico_log("Wi-Fi: network reset failed (flash)");
    return;
  }
  sc_pico_log("Wi-Fi: network reset: saved networks wiped");
  close_setup_ap();
  cyw43_arch_disable_sta_mode();
  wifi.phase = STATION_IDLE;
  cyw43_arch_enable_sta_mode();
  configure_station();
  open_setup_ap(false);
}

/* ---- the public functions ------------------------------------------ */

void sc_pico_wifi_setup(void) {
  memset(&wifi, 0, sizeof wifi);
  /* The CYW43 driver and lwIP (poll mode: both run inside
   * cyw43_arch_poll on the main loop). The chip itself powers up and
   * loads its firmware at the first interface enable, below. Its SPI
   * runs on a PIO state machine it claims; the SCSI bus is plain GPIO. */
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
  sc_pico_log("Wi-Fi: device %s, AP SSID %s, password %s", wifi.device.id,
              wifi.device.ap_ssid, wifi.ap_password);
  sc_pico_log("Wi-Fi: QR WIFI:S:%s;T:WPA;P:%s;;", wifi.device.ap_ssid,
              wifi.ap_password);

  if(sc_pico_flash_open(&wifi.flash) != 0)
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

  /* The station comes up either way: the portal scans and test-joins
   * through it, the saved networks are joined through it. The first
   * cyw43 call powers the chip and loads its firmware. */
  cyw43_arch_enable_sta_mode();
  if((cyw43_state.itf_state & (1u << CYW43_ITF_STA)) == 0) {
    sc_pico_log("Wi-Fi: the CYW43 did not start, Wi-Fi off");
    wifi.is_enabled = false;
    return;
  }
  configure_station();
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

void sc_pico_wifi_poll(void) {
  if(wifi.is_enabled == false) return;
  carry_out_requests();
  uint32_t now_ms = sys_now();
  if(now_ms - wifi.last_poll_ms < POLL_INTERVAL_MS) return;
  wifi.last_poll_ms = now_ms;
  poll_station(now_ms);
  if(wifi.is_setup_ready) sc_setup_poll(&wifi.setup, now_ms);
  /* sc_setup_poll may have asked for the AP's close */
  carry_out_requests();
  manage_saved_networks(now_ms);
  poll_factory_reset(now_ms);
}

bool sc_pico_wifi_is_on(void) { return wifi.is_enabled; }

struct netif* sc_pico_wifi_station(void) {
  if(wifi.is_enabled == false || wifi.phase != STATION_UP) return NULL;
  return get_station_interface();
}
