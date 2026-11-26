/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_CONFIG_H
#define SC_CONFIG_H

/* The config record: Sancho's network section of the data partition
 * (setup spec Part A "Flash record", plan S2): up to three saved Wi-Fi
 * networks, the device name and the pairing secret the page got at
 * setup. Kept power-safe as an A/B record (sc_record.h) at the start of
 * the data partition. Portable: no heap, no stdio, no host byte order.
 *
 * Payload, version 1, every byte placed by hand (SC_CONFIG_PAYLOAD_BYTES):
 *
 *   0            payload version (1)
 *   1            networks saved (0..3)
 *   2 + 97 * i   network i (0 = newest), always all three slots:
 *                  +0  SSID bytes (1..32)
 *                  +1  SSID, zero-padded to 32
 *                  +33 PSK bytes (0 = open, else 8..63)
 *                  +34 PSK, zero-padded to 63
 *   293          name bytes (0..32)
 *   294          name, zero-padded to 32
 *   326          pairing secret, 32 bytes
 */

#include <stdbool.h>
#include <stdint.h>

#include "sc_flash.h"

/* networks kept; a fourth pushes out the oldest */
#define SC_CONFIG_NETWORKS 3
/* an SSID's bytes at most (802.11) */
#define SC_CONFIG_SSID_MAX 32
/* a WPA passphrase's characters: 8 to 63 printable ASCII (802.11i) */
#define SC_CONFIG_PSK_MIN 8
#define SC_CONFIG_PSK_MAX 63
/* the device name's bytes at most (UTF-8) */
#define SC_CONFIG_NAME_MAX 32
/* the pairing secret's bytes */
#define SC_CONFIG_PAIRING_BYTES 32
/* the payload layout this file writes and reads */
#define SC_CONFIG_VERSION 1
/* the payload's bytes in version 1 (the table above) */
#define SC_CONFIG_PAYLOAD_BYTES 358
/* where the record lives in the data partition (plan S2): copy A at
 * 0x00000, copy B right after it, 4 KiB each */
#define SC_CONFIG_OFFSET 0x00000
#define SC_CONFIG_COPY_BYTES 0x1000

/* One saved Wi-Fi network. */
typedef struct sc_config_network {
  /* the SSID, NUL-terminated: 1..32 bytes, none of them NUL */
  char ssid[SC_CONFIG_SSID_MAX + 1];
  /* the passphrase, NUL-terminated: "" for an open network, else 8..63
   * printable ASCII characters */
  char psk[SC_CONFIG_PSK_MAX + 1];
} sc_config_network;

/* The whole record, as the firmware uses it. */
typedef struct sc_config {
  /* how many of networks are used (0..SC_CONFIG_NETWORKS) */
  uint32_t network_count;
  /* the saved networks, newest first (the one setup joined last) */
  sc_config_network networks[SC_CONFIG_NETWORKS];
  /* the device name the user gave, NUL-terminated; "" for none */
  char name[SC_CONFIG_NAME_MAX + 1];
  /* the secret handed to the page at setup (/setup/done) */
  uint8_t pairing[SC_CONFIG_PAIRING_BYTES];
} sc_config;

/* What sc_config_load found. */
typedef enum sc_config_found {
  /* a record was read into config */
  SC_CONFIG_FOUND,
  /* no valid copy, or one with a payload this firmware cannot read
   * (another version, or values out of range): treat as unprovisioned */
  SC_CONFIG_EMPTY,
  /* the flash failed to read, the region is too small for the record,
   * or the payload is longer than version 1's (a newer firmware's) */
  SC_CONFIG_FAILED
} sc_config_found;

/* Reads the newest valid copy of the record from the data partition.
 * flash   the data partition
 * config  receives the record (zeroed when none is found)
 * Returns what it found. */
sc_config_found sc_config_load(const sc_flash* flash, sc_config* config);

/* Writes config as the record's next copy (the older of the two), so a
 * power cut mid-write leaves the previous record readable.
 * Returns 0, or -1 (config out of range, or the flash failed). */
int32_t sc_config_save(const sc_flash* flash, const sc_config* config);

/* Factory reset of the network section: erases both copies, so the next
 * boot is unprovisioned. The factory and scanner sections are not
 * touched. Returns 0, or -1 (the flash failed). */
int32_t sc_config_wipe(const sc_flash* flash);

/* Puts a network first in config (newest), dropping an older entry with
 * the same SSID and, when all slots are full, the oldest one.
 * ssid  1..32 bytes, NUL-terminated
 * psk   "" (open) or 8..63 printable ASCII characters
 * Returns 0, or -1 (ssid or psk out of range: config unchanged). */
int32_t sc_config_add_network(sc_config* config, const char* ssid,
                              const char* psk);

/* config as payload bytes (the table at the top).
 * Returns 0, or -1 (a field out of range: out untouched). */
int32_t sc_config_pack(const sc_config* config,
                       uint8_t out[SC_CONFIG_PAYLOAD_BYTES]);

/* payload bytes back into config (zeroed first).
 * Returns 0, or -1 (another version, another length, or a field out of
 * range). */
int32_t sc_config_unpack(const uint8_t* payload, uint32_t length,
                         sc_config* config);

/* true when ssid is 1..32 bytes (strlen) */
bool sc_config_is_ssid_valid(const char* ssid);
/* true when psk is "" or 8..63 printable ASCII characters */
bool sc_config_is_psk_valid(const char* psk);

#endif
