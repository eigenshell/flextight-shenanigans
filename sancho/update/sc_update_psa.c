/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_update_psa.h"

#include <psa/crypto.h>
#include <stdbool.h>
#include <stdint.h>

#define SECP256K1_BITS 256

static void drop_any_unfinished_hash(sc_update_psa* psa) {
  psa_hash_abort(&psa->hash);
  psa->hash = psa_hash_operation_init();
}

static int32_t start_hash(void* context) {
  sc_update_psa* psa = context;
  drop_any_unfinished_hash(psa);
  return psa_hash_setup(&psa->hash, PSA_ALG_SHA_256) == PSA_SUCCESS ? 0 : -1;
}

static int32_t add_hash(void* context, const uint8_t* data, uint32_t length) {
  sc_update_psa* psa = context;
  return psa_hash_update(&psa->hash, data, length) == PSA_SUCCESS ? 0 : -1;
}

static int32_t finish_hash(void* context, uint8_t digest[SC_SHA256_BYTES]) {
  sc_update_psa* psa = context;
  size_t length = 0;
  psa_status_t status =
    psa_hash_finish(&psa->hash, digest, SC_SHA256_BYTES, &length);
  return status == PSA_SUCCESS && length == SC_SHA256_BYTES ? 0 : -1;
}

int32_t sc_update_psa_init(sc_update_psa* psa) {
  if(psa_crypto_init() != PSA_SUCCESS) return -1;
  psa->hash = psa_hash_operation_init();
  psa->sha256.start = start_hash;
  psa->sha256.add = add_hash;
  psa->sha256.finish = finish_hash;
  psa->sha256.context = psa;
  return 0;
}

bool sc_update_psa_verify(void* context,
                          const uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES],
                          const uint8_t digest[SC_SHA256_BYTES],
                          const uint8_t signature[SC_UPDATE_SIGNATURE_BYTES]) {
  (void)context;
  psa_key_attributes_t attributes = psa_key_attributes_init();
  psa_set_key_type(&attributes,
                   PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_K1));
  psa_set_key_bits(&attributes, SECP256K1_BITS);
  psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_VERIFY_HASH);
  psa_set_key_algorithm(&attributes, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  psa_key_id_t key = 0;
  if(psa_import_key(&attributes, public_key, SC_UPDATE_PUBLIC_KEY_BYTES,
                    &key) != PSA_SUCCESS) {
    return false;
  }
  psa_status_t status =
    psa_verify_hash(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), digest,
                    SC_SHA256_BYTES, signature, SC_UPDATE_SIGNATURE_BYTES);
  psa_destroy_key(key);
  return status == PSA_SUCCESS;
}
