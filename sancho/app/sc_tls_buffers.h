/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_TLS_BUFFERS_H
#define SC_TLS_BUFFERS_H

#include <mbedtls/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SC_TLS_RECEIVE_BUFFER_AT_REST_BYTES 512
#define SC_TLS_SEND_BUFFER_AT_REST_FOR_AN_ALERT_BYTES 128

#define SC_TLS_AGAIN (-2)
#define SC_TLS_PEER_CLOSED 0
#define SC_TLS_BROKEN (-1)

typedef struct sc_tls_bio {
  int32_t (*send)(void* context, const uint8_t* bytes, size_t n);
  int32_t (*receive)(void* context, uint8_t* bytes, size_t n);
  void* context;
} sc_tls_bio;

typedef struct sc_tls_buffers {
  size_t receive_bytes;
  size_t send_bytes;
  bool is_header_byte_held_until_memory_for_its_record;
  uint8_t held_header_byte;
} sc_tls_buffers;

void sc_tls_buffers_begin_after_setup(sc_tls_buffers* buffers,
                                      mbedtls_ssl_context* ssl);

int32_t sc_tls_buffers_receive_growing_at_a_records_header(
  sc_tls_buffers* buffers, mbedtls_ssl_context* ssl, const sc_tls_bio* bio,
  uint8_t* read_into, size_t n);

int32_t sc_tls_buffers_hold_a_write(sc_tls_buffers* buffers,
                                    mbedtls_ssl_context* ssl, size_t n);

void sc_tls_buffers_rest_after_all_is_read(sc_tls_buffers* buffers,
                                           mbedtls_ssl_context* ssl);

void sc_tls_buffers_end_before_the_session(sc_tls_buffers* buffers,
                                           mbedtls_ssl_context* ssl);

#endif
