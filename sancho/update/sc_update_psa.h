/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_UPDATE_PSA_H
#define SC_UPDATE_PSA_H

#include <psa/crypto.h>

#if !defined(PSA_WANT_ALG_SHA_256) || \
  !defined(PSA_WANT_ALG_ECDSA) ||     \
  !defined(PSA_WANT_ECC_SECP_K1_256)
#error "sc_update_psa needs PSA SHA-256, ECDSA and secp256k1"
#endif
#include <stdbool.h>
#include <stdint.h>

#include "sc_slot.h"
#include "sc_update.h"

typedef struct sc_update_psa {
  psa_hash_operation_t hash;
  sc_sha256 sha256;
} sc_update_psa;

int32_t sc_update_psa_init(sc_update_psa* psa);

bool sc_update_psa_verify(
  void* unused_context,
  const uint8_t secp256k1_public_key_04_x_y[SC_UPDATE_PUBLIC_KEY_BYTES],
  const uint8_t sha256_digest[SC_SHA256_BYTES],
  const uint8_t ecdsa_r_then_s[SC_UPDATE_SIGNATURE_BYTES]);

#endif
