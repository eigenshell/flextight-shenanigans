/* SPDX-License-Identifier: GPL-2.0-or-later */
/* mbedTLS 3.6 (pico-sdk 2.2.0's) for the server firmware (the Pico port,
 * Part D): an HTTPS server and nothing else. TLS 1.2 only, one suite
 * (ECDHE-ECDSA-AES128-GCM-SHA256: every browser the page runs on offers
 * it), ECDHE on X25519 or P-256, the certificate's key P-256 (made at
 * first boot, sc_pico_tls.c), session tickets (a browser's next
 * connection skips the ECDHE and the signature). PSA's SHA-1 for the
 * WebSocket's accept key (sc_ws.c), base64 with it. The entropy is the
 * RP2350's TRNG (pico_mbedtls.c's mbedtls_hardware_poll). RAM: the
 * record buffers are the most (in 16 KiB: a browser sends full records;
 * out 4 KiB), the AES tables stay in flash. pico_mbedtls_config.h
 * includes this file by its name. */
#ifndef SC_PICO_MBEDTLS_CONFIG_H
#define SC_PICO_MBEDTLS_CONFIG_H

/* the platform */
#define MBEDTLS_HAVE_ASM
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_MPI_MAX_SIZE 64

/* the crypto the suite and the certificate take */
#define MBEDTLS_AES_C
#define MBEDTLS_GCM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_MD_C
#define MBEDTLS_SHA1_C
#define MBEDTLS_SHA224_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_NIST_OPTIM
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECP_DP_CURVE25519_ENABLED
#define MBEDTLS_ECDH_C
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_PSA_CRYPTO_C
#define MBEDTLS_PSA_KEY_SLOT_COUNT 4

/* keys and certificates, DER only */
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_PK_WRITE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_CREATE_C
#define MBEDTLS_X509_CRT_WRITE_C

/* TLS 1.2, the server side */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_SESSION_TICKETS
#define MBEDTLS_SSL_TICKET_C
#define MBEDTLS_SSL_CIPHERSUITES MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256
#define MBEDTLS_SSL_IN_CONTENT_LEN 16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096

#endif
