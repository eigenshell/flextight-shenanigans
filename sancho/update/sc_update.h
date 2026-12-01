/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_UPDATE_H
#define SC_UPDATE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "sc_flash.h"
#include "sc_slot.h"

#define SC_UPDATE_MANIFEST_MAX 4096
#define SC_UPDATE_VERSION_MAX 48
#define SC_UPDATE_URL_MAX 256
#define SC_UPDATE_CHANGELOG_LINE_MAX 200
#define SC_UPDATE_CHANGELOG_MAX 3072
#define SC_UPDATE_VERIFY_STEP_BYTES (64 * 1024)
#define SC_UPDATE_SIGNATURE_BYTES 64
#define SC_UPDATE_PUBLIC_KEY_BYTES 65
#define SC_UPDATE_JSON_ESCAPE_MAX_BYTES 6
#define SC_UPDATE_ERROR_TEXT_MAX 200
#define SC_UPDATE_STATUS_KEYS_AND_VERSIONS_BYTES 512
#define SC_UPDATE_STATUS_MAX                                    \
  (SC_UPDATE_JSON_ESCAPE_MAX_BYTES * SC_UPDATE_CHANGELOG_MAX +  \
   SC_UPDATE_JSON_ESCAPE_MAX_BYTES * SC_UPDATE_ERROR_TEXT_MAX + \
   SC_UPDATE_STATUS_KEYS_AND_VERSIONS_BYTES)

typedef enum sc_update_channel {
  SC_UPDATE_CHANNEL_RELEASE,
  SC_UPDATE_CHANNEL_MAIN
} sc_update_channel;

typedef enum sc_update_state {
  SC_UPDATE_IDLE,
  SC_UPDATE_CHECKING,
  SC_UPDATE_DOWNLOADING,
  SC_UPDATE_VERIFYING,
  SC_UPDATE_READY,
  SC_UPDATE_FAILED
} sc_update_state;

typedef struct sc_update_manifest {
  char version[SC_UPDATE_VERSION_MAX];
  uint32_t build;
  sc_update_channel channel;
  uint32_t size_bytes;
  uint8_t sha256[SC_SHA256_BYTES];
  char url[SC_UPDATE_URL_MAX];
  char changelog[SC_UPDATE_CHANGELOG_MAX];
  uint8_t signature[SC_UPDATE_SIGNATURE_BYTES];
  uint32_t signed_bytes;
} sc_update_manifest;

typedef bool sc_update_verify(
  void* context,
  const uint8_t secp256k1_public_key_04_x_y[SC_UPDATE_PUBLIC_KEY_BYTES],
  const uint8_t sha256_digest[SC_SHA256_BYTES],
  const uint8_t ecdsa_r_then_s[SC_UPDATE_SIGNATURE_BYTES]);

#ifndef SC_WAKE_FUNCTION
#define SC_WAKE_FUNCTION
typedef void sc_signal_only_wake_function(void* context);
#endif

typedef bool sc_update_is_busy(void* context);

typedef struct sc_update_config {
  const char* running_version;
  uint32_t running_build;
  const uint8_t* compiled_in_public_key;
  const sc_sha256* sha256;
  sc_update_verify* verify;
  void* verify_context;
  const sc_flash* slot;
  sc_update_is_busy* is_busy;
  void* busy_context;
  sc_signal_only_wake_function* on_status_changed_or_null;
  void* status_changed_context;
} sc_update_config;

typedef struct sc_update {
  sc_update_config config;
  sc_update_channel channel;
  sc_update_channel boot_channel;
  sc_update_state state;
  bool has_available;
  sc_update_manifest available;
  sc_slot_writer writer;
  ft_err error;
  uint32_t last_told_progress_whole_percent;
} sc_update;

typedef enum sc_update_install {
  SC_UPDATE_INSTALL_STARTED,
  SC_UPDATE_INSTALL_BUSY,
  SC_UPDATE_INSTALL_NONE,
  SC_UPDATE_INSTALL_NOT_IDLE,
  SC_UPDATE_INSTALL_FAILED
} sc_update_install;

const char* sc_update_channel_name(sc_update_channel channel);

int32_t sc_update_channel_from_name(const char* name,
                                    sc_update_channel* channel_out);

int32_t sc_update_parse_manifest(const char* text, uint32_t length,
                                 sc_update_manifest* manifest, ft_err* error);

int32_t sc_update_check_signature(
  const char* text, const sc_update_manifest* manifest, const sc_sha256* sha256,
  sc_update_verify* verify, void* verify_context,
  const uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES], ft_err* error);

void sc_update_init(sc_update* update, const sc_update_config* config,
                    sc_update_channel boot_channel);

int32_t sc_update_begin_check(sc_update* update, ft_err* error);

int32_t sc_update_take_manifest(sc_update* update, const char* text,
                                uint32_t length);

void sc_update_fail_check(sc_update* update, const char* reason);

int32_t sc_update_set_channel(sc_update* update, sc_update_channel channel,
                              ft_err* error);

sc_update_install sc_update_begin_install(sc_update* update);

int32_t sc_update_add(sc_update* update, const uint8_t* data, uint32_t length);

int32_t sc_update_finish(sc_update* update);

sc_update_state sc_update_verify_step(sc_update* update);

void sc_update_fail_download(sc_update* update, const char* reason);

bool sc_update_may_restart(sc_update* update);

int32_t sc_update_write_status(const sc_update* update, char* out,
                               uint32_t capacity);

#endif
