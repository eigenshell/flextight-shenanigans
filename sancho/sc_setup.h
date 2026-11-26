/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_SETUP_H
#define SC_SETUP_H

/* The Wi-Fi setup portal (setup spec Part A, plan S3), without HTTP:
 * the platform's server hands each request on the setup AP to
 * sc_setup_handle and sends the reply it fills; the platform's radio
 * sits behind sc_setup_radio. The Pico serves it on its AP
 * (192.168.4.1); ftwebd_fake serves it on the host against a fake
 * radio. Portable: no heap (the caller owns sc_setup), no stdio, no
 * clock (sc_setup_poll gets the time), no host byte order.
 *
 *   any Host but 192.168.4.1  302 to http://192.168.4.1/setup
 *   GET  /                    302 to /setup
 *   GET  /setup               the portal page (gzip)
 *   POST /setup/scan          starts a scan: 202
 *   GET  /setup/scan          {"busy","networks":[{ssid,rssi,auth}]}
 *   POST /setup/join          {"ssid","psk"[,"name"]}: 202, 400, 409
 *   GET  /setup/status        {state,reason,ip,device,kind,url,
 *                              fingerprint}
 *   POST /setup/done          writes the config record: 200
 *                             {url,fingerprint,pairing}, 409, 500
 *
 * Nothing is written to flash before /setup/done. Not thread-safe:
 * call every sc_setup_* from one thread (or under one lock). */

#include <stdbool.h>
#include <stdint.h>

#include "sc_config.h"
#include "sc_flash.h"

/* the setup AP's own address (plan S5): a request naming any other
 * host (a captive probe) is sent to the portal there */
#define SC_SETUP_AP_ADDRESS "192.168.4.1"
/* a join still busy after this long fails with reason "timeout" */
#define SC_SETUP_JOIN_TIMEOUT_MS 30000
/* the AP closes this long after /setup/done (the page reads the URL) */
#define SC_SETUP_CLOSE_AFTER_MS 10000
/* the most networks one scan hands over (sc_setup_radio.scan_results) */
#define SC_SETUP_SCAN_MAX 24
/* a request body at its longest; a longer one is refused (400) */
#define SC_SETUP_BODY_MAX 1024
/* a JSON reply at its longest (a full scan list stops short of it) */
#define SC_SETUP_REPLY_MAX 4096

/* A network's security, as a scan reports it. */
typedef enum sc_setup_auth {
  SC_SETUP_AUTH_OPEN,
  SC_SETUP_AUTH_WPA,
  SC_SETUP_AUTH_WPA2,
  SC_SETUP_AUTH_WPA3
} sc_setup_auth;

/* One network a scan saw. */
typedef struct sc_setup_network {
  /* the SSID, NUL-terminated; "" for a hidden network (the radio
   * reports those as length 0 or as NUL bytes: give "" for both) */
  char ssid[SC_CONFIG_SSID_MAX + 1];
  /* signal strength in dBm (-30 strong, -90 weak) */
  int16_t rssi;
  /* the security it asks for */
  sc_setup_auth auth;
} sc_setup_network;

/* How a join is going (sc_setup_radio.join_poll). */
typedef enum sc_setup_join {
  /* still associating or waiting for DHCP */
  SC_SETUP_JOIN_BUSY,
  /* associated and DHCP gave an address */
  SC_SETUP_JOIN_CONNECTED,
  /* gave up; the reason says why */
  SC_SETUP_JOIN_FAILED
} sc_setup_join;

/* Why a join failed (the status' "reason"). */
typedef enum sc_setup_reason {
  /* no failure (null) */
  SC_SETUP_REASON_NONE,
  /* the network refused the passphrase ("password") */
  SC_SETUP_REASON_PASSWORD,
  /* no network with that SSID in range ("no_network") */
  SC_SETUP_REASON_NO_NETWORK,
  /* associated, but no DHCP answer ("no_dhcp") */
  SC_SETUP_REASON_NO_DHCP,
  /* still busy after SC_SETUP_JOIN_TIMEOUT_MS ("timeout"); sc_setup's
   * own, a radio may report it too */
  SC_SETUP_REASON_TIMEOUT,
  /* anything else ("other") */
  SC_SETUP_REASON_OTHER
} sc_setup_reason;

/* The platform's radio (Pico: cyw43 in AP+STA; ftwebd_fake: a script)
 * and its random numbers. Each function gets ctx back. */
typedef struct sc_setup_radio {
  /* starts a scan, the AP staying up. 0, or -1 (the radio is busy) */
  int32_t (*scan_start)(void* ctx);
  /* the networks the last scan saw so far, raw (any order, the same
   * SSID more than once, hidden ones too) into out, at most capacity.
   * *is_busy: true while the scan still runs. Before any scan: 0
   * networks, not busy. Returns the count, or -1 */
  int32_t (*scan_results)(void* ctx, sc_setup_network* out, uint32_t capacity,
                          bool* is_busy);
  /* starts joining ssid (1..32 bytes) with psk ("" = open) as a station
   * while the AP stays up; leaves any earlier join or link first.
   * 0, or -1 (the radio is busy) */
  int32_t (*join_start)(void* ctx, const char* ssid, const char* psk);
  /* how the join started last goes. CONNECTED: ipv4 receives the
   * address (ipv4[0] = a of a.b.c.d). FAILED: *reason receives why.
   * Also called while connected: FAILED then means the link was lost */
  sc_setup_join (*join_poll)(void* ctx, sc_setup_reason* reason,
                             uint8_t ipv4[4]);
  /* closes the setup AP (its DHCP and DNS too); the station stays */
  void (*ap_close)(void* ctx);
  /* fills out with length random bytes for the pairing secret (Pico:
   * the hardware RNG; host: getrandom). 0, or -1 */
  int32_t (*fill_random)(void* ctx, uint8_t* out, uint32_t length);
  /* the platform's handle, passed back to each call */
  void* ctx;
} sc_setup_radio;

/* Which kind of unit this is (setup spec Part B). */
typedef enum sc_setup_kind {
  /* FOSS firmware, no factory section: self-signed certificate
   * ("self-flashed") */
  SC_SETUP_SELF_FLASHED,
  /* factory section present: enrolled, a real certificate
   * ("licensed") */
  SC_SETUP_LICENSED
} sc_setup_kind;

/* What the unit is, as the portal tells it. sc_setup keeps the pointer
 * and reads it at every request: the platform may fill fingerprint
 * later (a self-signed certificate made once the LAN IP is known). */
typedef struct sc_setup_device {
  /* "XXXX": the last 4 hex digits, upper case, of the RP2350's unique
   * id (plan S5); NUL-terminated */
  char id[5];
  /* the setup AP's SSID, "Sancho-XXXX" (the status' "device") */
  char ap_ssid[SC_CONFIG_SSID_MAX + 1];
  /* self-flashed or licensed (the status' "kind") */
  sc_setup_kind kind;
  /* sha256 of the HTTPS certificate, 64 lower-case hex digits; "" when
   * there is none to show (licensed units: a real certificate) */
  char fingerprint[65];
} sc_setup_device;

/* Where setup is (the status' "state"). */
typedef enum sc_setup_state {
  /* no join yet ("idle") */
  SC_SETUP_IDLE,
  /* a join runs ("joining") */
  SC_SETUP_JOINING,
  /* the join worked; /setup/done may save it ("connected") */
  SC_SETUP_CONNECTED,
  /* the join failed; another may start ("failed") */
  SC_SETUP_FAILED,
  /* saved; the AP closes soon ("done") */
  SC_SETUP_DONE
} sc_setup_state;

/* One answer, for the platform's server to send. Send Cache-Control:
 * no-store and Connection: close with every one. */
typedef struct sc_setup_reply {
  /* the HTTP status: 200, 202, 302, 400, 404, 405, 409, 500, 503 */
  uint16_t status;
  /* the Content-Type header */
  const char* content_type;
  /* body_length bytes to send; valid until the next sc_setup_handle */
  const uint8_t* body;
  uint32_t body_length;
  /* the Content-Encoding header ("gzip"), or NULL for none */
  const char* content_encoding;
  /* the Location header (status 302), or NULL for none */
  const char* location;
} sc_setup_reply;

/* Setup's state: the caller owns it (static or on its own stack) and
 * hands it to every call. Fields are sc_setup's; read them only
 * through the functions below. */
typedef struct sc_setup {
  /* the data partition (plan S2), the radio and the unit, as given to
   * sc_setup_init */
  const sc_flash* flash;
  const sc_setup_radio* radio;
  const sc_setup_device* device;
  /* the config record: as read at init, then as saved at done */
  sc_config config;
  /* true when config holds a record (read at init, or saved) */
  bool has_config;
  /* the record /setup/done is writing (kept off the stack) */
  sc_config saving;
  /* where setup is, why the last join failed, the joined address */
  sc_setup_state state;
  sc_setup_reason reason;
  uint8_t ipv4[4];
  /* the network the last join was for (saved at done) */
  sc_config_network joining;
  /* the device name posted with it ("" keeps the saved one) */
  char name[SC_CONFIG_NAME_MAX + 1];
  /* true once a poll saw the join start; join_started_ms is that time */
  bool is_join_timed;
  uint32_t join_started_ms;
  /* true once a poll saw done; done_ms is that time */
  bool is_done_timed;
  uint32_t done_ms;
  /* true once ap_close was called */
  bool is_ap_closed;
  /* the answer /setup/done gave (repeated if posted again) */
  char done_reply[256];
  uint32_t done_reply_length;
  /* the radio's raw scan, sorted and thinned for each GET */
  sc_setup_network scan[SC_SETUP_SCAN_MAX];
  /* the last JSON reply's text */
  char reply_text[SC_SETUP_REPLY_MAX];
} sc_setup;

/* Starts setup: reads the config record (none or unreadable: setup
 * starts empty), state idle. Nothing is written.
 * setup   receives the state
 * flash   the data partition (plan S2): the config record sits at
 *         SC_CONFIG_OFFSET; it must outlive setup
 * radio   the platform's radio; it must outlive setup
 * device  the unit's identity; it must outlive setup (read at every
 *         request)
 * Returns 0, or -1 (an argument is NULL, or the flash is too small or
 * its sectors do not fit the record). */
int32_t sc_setup_init(sc_setup* setup, const sc_flash* flash,
                      const sc_setup_radio* radio,
                      const sc_setup_device* device);

/* Answers one HTTP request on the setup AP.
 * method       "GET", "POST", ...
 * host         the Host header ("" for none): anything but
 *              SC_SETUP_AP_ADDRESS (optionally with ":80") is a 302
 * path         the request target; a "?query" is ignored
 * body         the request body (NULL when body_length is 0)
 * body_length  its bytes
 * reply        receives the answer (always filled) */
void sc_setup_handle(sc_setup* setup, const char* method, const char* host,
                     const char* path, const char* body, uint32_t body_length,
                     sc_setup_reply* reply);

/* Drives what happens between requests: the join's progress and its
 * timeout, and the AP's close SC_SETUP_CLOSE_AFTER_MS after
 * /setup/done. Call it often (every 100 ms or so), also between
 * requests.
 * now_ms  a millisecond clock (any start; wrapping is fine) */
void sc_setup_poll(sc_setup* setup, uint32_t now_ms);

/* true when the config record holds a network, so the boot can join it
 * as a station without opening the AP (read at init, or saved at
 * done) */
bool sc_setup_has_network(const sc_setup* setup);

/* The config record (networks newest first), or NULL when there is
 * none. Valid until the next sc_setup_* call. */
const sc_config* sc_setup_saved_config(const sc_setup* setup);

/* true once the AP was closed after /setup/done */
bool sc_setup_is_ap_closed(const sc_setup* setup);

#endif
