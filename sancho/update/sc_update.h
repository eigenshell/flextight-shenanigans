/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Sancho's own update (notes/specs/2026-11-23-sancho-pico-update-design.md):
 * the channel's manifest checked against the public key compiled into
 * the running firmware, "update X available" for the page, and only
 * after the page's Install the image streamed into the inactive slot
 * (sc_slot.h), never while a task is queued, running or waiting. The
 * platform does the fetching (the Pico: HTTPS over cyw43; ftwebd_fake:
 * files) and hands the bytes here, and restarts into the slot when
 * sc_update_may_restart says so (the Pico: TBYB). No heap, no stdio,
 * no clock. Not thread-safe: the caller holds one lock around every
 * call.
 *
 * The manifest (one per channel, at most SC_UPDATE_MANIFEST_MAX bytes)
 * is text, one "key value" per line, each line ended by "\n" (no "\r",
 * no tab, no empty line), in exactly this order:
 *
 *   sancho-update 1
 *   version 1.0.0-alpha2
 *   build 380
 *   channel release
 *   size 1203456
 *   sha256 <64 lower-case hex digits: the image's SHA-256>
 *   url https://<host>/<path>/sancho-1.0.0-alpha2.bin
 *   changelog <one line of the changelog>       (0 or more such lines)
 *   sig <128 lower-case hex digits: ECDSA r then s, 32 bytes each>
 *
 * Nothing after the sig line. A value is never empty and has no space
 * at its start or end. version: [0-9A-Za-z.+_-], 1..47 characters.
 * build: the image's place in the order of builds, higher is newer
 * (the commit count it was built at). channel: "release" or "main".
 * build and size: decimal, no leading zero, 1 to 4294967295. url:
 * https://host/path (host: letters, digits, '.', '-', ':'; path: at
 * least one URL character, no space, quote or backslash), under
 * SC_UPDATE_URL_MAX. changelog: UTF-8 without control characters, each
 * line under SC_UPDATE_CHANGELOG_LINE_MAX bytes, all of them joined by
 * "\n" under SC_UPDATE_CHANGELOG_MAX. Every other line is printable
 * ASCII.
 *
 * Signed bytes: the manifest from its first byte up to, not including,
 * the "s" of "sig" (so the magic line and every field, the build and
 * the image's size and SHA-256 among them, each with its "\n"). sig is
 * the ECDSA signature on the secp256k1 curve of the SHA-256 of those
 * bytes, what `openssl dgst -sha256 -sign key.pem` makes of them (DER
 * there; here r and s, big-endian, 32 bytes each).
 * tools/release/release.py writes manifests.
 *
 * Which manifest is offered (spec: "downgrade only by switching channel
 * back explicitly"): on the channel the running firmware started on,
 * only a higher build than its own; on another channel, which only the
 * user's switch makes, any build of another version, older ones too.
 * The running version and build are the ones the build stamped from git
 * (release.py stamp: sc_version.h), the same release.py signs into the
 * manifest, so the update just installed is never offered again. */
#ifndef SC_UPDATE_H
#define SC_UPDATE_H

#include <stdbool.h>
#include <stdint.h>

#include "ft.h"
#include "sc_flash.h"
#include "sc_slot.h"

/* a manifest's text at its longest */
#define SC_UPDATE_MANIFEST_MAX 4096
/* a version's text at its longest, NUL included */
#define SC_UPDATE_VERSION_MAX 48
/* an image's URL at its longest, NUL included */
#define SC_UPDATE_URL_MAX 256
/* one changelog line at its longest, NUL included */
#define SC_UPDATE_CHANGELOG_LINE_MAX 200
/* the changelog (its lines joined by "\n") at its longest, NUL
 * included */
#define SC_UPDATE_CHANGELOG_MAX 3072
/* the slot read back per sc_update_verify_step */
#define SC_UPDATE_VERIFY_STEP_BYTES (64 * 1024)
/* an ECDSA signature: r then s */
#define SC_UPDATE_SIGNATURE_BYTES 64
/* a secp256k1 public key, uncompressed: 0x04, then x and y */
#define SC_UPDATE_PUBLIC_KEY_BYTES 65
/* the longest JSON sc_update_write_status writes, NUL included: the
 * changelog escaped (six bytes a byte at worst), the error escaped, the
 * versions and the keys */
#define SC_UPDATE_STATUS_MAX (6 * SC_UPDATE_CHANGELOG_MAX + 6 * 200 + 512)

/* Which builds a Sancho follows. */
typedef enum sc_update_channel {
  /* the tagged releases (the default) */
  SC_UPDATE_CHANNEL_RELEASE,
  /* every green build of main */
  SC_UPDATE_CHANNEL_MAIN
} sc_update_channel;

/* Where the update is (GET /api/update's state). */
typedef enum sc_update_state {
  /* nothing under way (an update may be available) */
  SC_UPDATE_IDLE,
  /* the channel's manifest is being fetched */
  SC_UPDATE_CHECKING,
  /* the image is streaming into the slot */
  SC_UPDATE_DOWNLOADING,
  /* the image has come; the slot is checked */
  SC_UPDATE_VERIFYING,
  /* the slot holds the signed image: the restart comes when idle */
  SC_UPDATE_READY,
  /* the last check or install failed (update->error says why) */
  SC_UPDATE_FAILED
} sc_update_state;

/* A manifest, parsed (sc_update_parse_manifest). */
typedef struct sc_update_manifest {
  /* the image's version */
  char version[SC_UPDATE_VERSION_MAX];
  /* the image's build: higher is newer */
  uint32_t build;
  /* the channel it was published on */
  sc_update_channel channel;
  /* the image's length */
  uint32_t size_bytes;
  /* the image's SHA-256 */
  uint8_t sha256[SC_SHA256_BYTES];
  /* where the image is (https://) */
  char url[SC_UPDATE_URL_MAX];
  /* the changelog's lines joined by "\n" ("" for none) */
  char changelog[SC_UPDATE_CHANGELOG_MAX];
  /* the signature: r then s, big-endian */
  uint8_t signature[SC_UPDATE_SIGNATURE_BYTES];
  /* the manifest's first signed_bytes bytes are the signed ones */
  uint32_t signed_bytes;
} sc_update_manifest;

/* true when signature (r then s) is a valid ECDSA secp256k1 signature
 * of digest (a SHA-256) by public_key (0x04, x, y). The platform's
 * (mbedTLS's PSA: sc_update_psa.h). */
typedef bool sc_update_verify(
  void* context, const uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES],
  const uint8_t digest[SC_SHA256_BYTES],
  const uint8_t signature[SC_UPDATE_SIGNATURE_BYTES]);

/* Called at each change a reader waits on: may only signal, never call
 * back in. */
#ifndef SC_WAKE_FUNCTION
#define SC_WAKE_FUNCTION
typedef void sc_wake_function(void* context);
#endif

/* true while a task is queued, running or waiting: no install starts
 * and no restart comes then (ftwebd: sc_queue_has_job). */
typedef bool sc_update_is_busy(void* context);

/* What the update needs from the platform; every pointer stays alive as
 * long as the update. */
typedef struct sc_update_config {
  /* the running firmware's version and build (SC_VERSION, SC_BUILD:
   * sc_version.h, stamped from git) */
  const char* current_version;
  uint32_t current_build;
  /* the update key compiled into the firmware:
   * SC_UPDATE_PUBLIC_KEY_BYTES bytes */
  const uint8_t* public_key;
  /* SHA-256 (the manifest's digest, the image's) */
  const sc_sha256* sha256;
  /* the signature check, and its context */
  sc_update_verify* verify;
  void* verify_context;
  /* the inactive slot: the only flash an update writes */
  const sc_flash* slot;
  /* the idle gate, and its context */
  sc_update_is_busy* is_busy;
  void* busy_context;
  /* told whenever what GET /api/update answers changed: the state, the
   * channel, what is available, the progress by whole percents (NULL:
   * no one). The page's signal to ask again (sc_events_changed), never
   * a clock */
  sc_wake_function* changed;
  void* changed_context;
} sc_update_config;

/* One Sancho's update. The caller owns the struct (static storage is
 * fine; it holds a manifest and a page). */
typedef struct sc_update {
  /* the platform's parts (sc_update_init) */
  sc_update_config config;
  /* the channel followed */
  sc_update_channel channel;
  /* the channel followed when the running firmware started
   * (sc_update_init): on it only a higher build is offered; on another,
   * any other version (the only way down) */
  sc_update_channel boot_channel;
  /* where the update is */
  sc_update_state state;
  /* the last check found a build to offer (the order above) */
  bool has_available;
  /* that version's manifest (has_available) */
  sc_update_manifest available;
  /* the image's write into the slot (downloading) */
  sc_slot_writer writer;
  /* failed: why */
  ft_err error;
  /* the progress last told, in whole percents of the image */
  uint32_t told_percent;
} sc_update;

/* What sc_update_begin_install did. */
typedef enum sc_update_install {
  /* downloading: the platform fetches available.url and hands its
   * bytes to sc_update_add */
  SC_UPDATE_INSTALL_STARTED,
  /* refused, nothing changed: a task is queued, running or waiting */
  SC_UPDATE_INSTALL_BUSY,
  /* refused, nothing changed: no update is available */
  SC_UPDATE_INSTALL_NONE,
  /* refused, nothing changed: the update is not idle (a check, a
   * download or a ready image under way) */
  SC_UPDATE_INSTALL_NOT_IDLE,
  /* the slot write did not start: failed (update->error) */
  SC_UPDATE_INSTALL_FAILED
} sc_update_install;

/* "release" or "main". */
const char* sc_update_channel_name(sc_update_channel channel);

/* name ("release" or "main") as a channel into *channel. 0, or -1 for
 * any other name (*channel unchanged). */
int32_t sc_update_channel_from_name(const char* name,
                                    sc_update_channel* channel);

/* A manifest's text (length bytes, no NUL needed) into manifest, strictly
 * as the format above says. The signature is not checked here
 * (sc_update_check_signature).
 *
 * Returns 0, or -1 (error names the line and what is wrong with it). */
int32_t sc_update_parse_manifest(const char* text, uint32_t length,
                                 sc_update_manifest* manifest, ft_err* error);

/* Whether manifest (parsed from text) carries public_key's signature
 * over its signed bytes. sha256 and verify are the platform's.
 *
 * Returns 0 when it does, or -1 (error) when it does not or the digest
 * failed. */
int32_t sc_update_check_signature(
  const char* text, const sc_update_manifest* manifest, const sc_sha256* sha256,
  sc_update_verify* verify, void* verify_context,
  const uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES], ft_err* error);

/* Starts the update idle, on channel (also its boot_channel: the Pico
 * passes the channel its config record keeps), nothing available
 * (config copied; what it points to stays the caller's). */
void sc_update_init(sc_update* update, const sc_update_config* config,
                    sc_update_channel channel);

/* A check of the channel begins: checking. The platform then fetches
 * the channel's manifest and calls sc_update_take_manifest, or
 * sc_update_fail_check when the fetch fails. (Spec: at boot and every
 * 6 h; after a channel change.)
 *
 * Returns 0, or -1 (error; nothing changed) unless idle or failed. */
int32_t sc_update_begin_check(sc_update* update, ft_err* error);

/* The fetched manifest (checking): parsed, its signature checked with
 * the compiled-in key, its channel the one followed, its image no
 * bigger than the slot. Then idle, has_available as the order at the
 * top says: on boot_channel when its build is higher than the running
 * one; on another channel when its version is not the running one
 * (older too: switching channel is how a downgrade comes).
 *
 * Returns 0, or -1 when not checking (nothing changes) or the manifest
 * was refused: then failed, nothing available (update->error says
 * why). */
int32_t sc_update_take_manifest(sc_update* update, const char* text,
                                uint32_t length);

/* The manifest's fetch failed (checking): failed, nothing available,
 * update->error = reason. Any other state: nothing changes. */
void sc_update_fail_check(sc_update* update, const char* reason);

/* Follows channel from now on: what was available is forgotten; the
 * caller checks the new channel (sc_update_begin_check), so the page
 * sees the target version before any install. On a channel other than
 * boot_channel that may be an older build; back on boot_channel only a
 * higher build is offered again.
 *
 * Returns 0, or -1 (error; nothing changed) unless idle or failed. */
int32_t sc_update_set_channel(sc_update* update, sc_update_channel channel,
                              ft_err* error);

/* The page's Install. Only when idle, an update available and no task
 * queued, running or waiting (the idle gate): the slot write starts
 * (sc_slot_start) and the state is downloading. See sc_update_install
 * for the refusals. */
sc_update_install sc_update_begin_install(sc_update* update);

/* The next length bytes of the image (downloading).
 *
 * Returns 0, or -1 when not downloading (nothing changes) or the slot
 * refused them (too many bytes, the flash failed): then the slot is
 * erased where it was written and the state failed (update->error). */
int32_t sc_update_add(sc_update* update, const uint8_t* data, uint32_t length);

/* The image's last byte came (downloading): its digest compared with
 * the signed SHA-256, then verifying (sc_update_verify_step).
 *
 * Returns 0 (verifying), or -1 when not downloading (nothing changes),
 * or the image is short or does not match: then the slot is erased
 * and the state failed. */
int32_t sc_update_finish(sc_update* update);

/* Verifying: the next SC_UPDATE_VERIFY_STEP_BYTES of the slot read back
 * and hashed again; after the last, compared with the signed SHA-256
 * (a page that did not program right shows here). In steps, so one
 * loop (the Pico's) serves the page in between. Returns the state
 * after the step: verifying (call again), ready, or failed (the slot
 * erased, update->error); any other state: nothing done. */
sc_update_state sc_update_verify_step(sc_update* update);

/* The image's download broke (downloading): the slot is erased where
 * it was written, failed, update->error = reason. Any other state:
 * nothing changes. */
void sc_update_fail_download(sc_update* update, const char* reason);

/* true when ready and no task is queued, running or waiting: the
 * platform restarts into the slot now (the Pico: TBYB, the bootrom
 * keeps the old slot until the new one buys itself in). */
bool sc_update_may_restart(sc_update* update);

/* GET /api/update's answer (seam A) as JSON into out, NUL-terminated:
 *
 *   {"current":"1.0.0-alpha1","current_build":372,"channel":"release",
 *    "available":{"version":"..","build":N,"size":N,
 *                 "changelog":".."}|null,
 *    "state":"idle|checking|downloading|verifying|ready|failed",
 *    "progress":N,"error":".."|null}
 *
 * available.build below current_build: a downgrade (another channel).
 * progress: the image's bytes taken so far (downloading), read back so
 * far (verifying), all of them (ready), else 0. error: failed only.
 *
 * Returns the length (without the NUL), or -1 when it does not fit
 * capacity (SC_UPDATE_STATUS_MAX always does). */
int32_t sc_update_write_status(const sc_update* update, char* out,
                               uint32_t capacity);

#endif
