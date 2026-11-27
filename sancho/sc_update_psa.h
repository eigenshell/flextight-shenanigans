/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_update's SHA-256 (sc_sha256) and signature check (sc_update_verify)
 * on mbedTLS's PSA crypto API: the same calls in mbedTLS 3.6 (the
 * pico-sdk, Debian trixie) and 4.x (the dev box). The build needs
 * SHA-256, ECDSA verification and the secp256k1 curve (4.x:
 * PSA_WANT_ECC_SECP_K1_256, on by default; 3.6 without a PSA config:
 * MBEDTLS_ECP_DP_SECP256K1_ENABLED and MBEDTLS_ECDSA_C, on by default;
 * the Pico's own mbedtls_config.h must turn them on). Not in
 * libsancho.a, which stays free of mbedTLS: whoever links mbedTLS
 * compiles it (ftwebd_fake, test/test_update, the Pico). */
#ifndef SC_UPDATE_PSA_H
#define SC_UPDATE_PSA_H

#include <psa/crypto.h>
#include <stdbool.h>
#include <stdint.h>

#include "sc_slot.h"
#include "sc_update.h"

/* One digest at a time on PSA. The caller owns the struct (static
 * storage is fine). */
typedef struct sc_update_psa {
  /* the digest under way */
  psa_hash_operation_t hash;
  /* the sc_sha256 over hash (context: this struct) */
  sc_sha256 sha256;
} sc_update_psa;

/* PSA started (psa_crypto_init: more calls are fine) and psa->sha256
 * made ready. 0, or -1 when PSA does not start. */
int32_t sc_update_psa_init(sc_update_psa* psa);

/* sc_update_verify on PSA: signature (r then s) of digest checked with
 * public_key (0x04, x, y) on secp256k1, ECDSA with SHA-256. context is
 * not used (NULL). false also when the key does not import. */
bool sc_update_psa_verify(void* context,
                          const uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES],
                          const uint8_t digest[SC_SHA256_BYTES],
                          const uint8_t signature[SC_UPDATE_SIGNATURE_BYTES]);

#endif
