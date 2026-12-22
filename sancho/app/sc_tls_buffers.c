/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_tls_buffers.h"

#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RECORD_HEADER_BYTES 5
#define RECORD_LENGTH_AT 3
#define RECORD_EXPANSION_TLS_1_2_ALLOWS_BYTES 2048
#define LONGEST_RECORD_BYTES            \
  (RECORD_HEADER_BYTES +                \
   (size_t)MBEDTLS_SSL_IN_CONTENT_LEN + \
   RECORD_EXPANSION_TLS_1_2_ALLOWS_BYTES)

typedef char mbedtls_allocates_at_least_the_content_and_a_header
  [MBEDTLS_SSL_IN_CONTENT_LEN >= SC_TLS_RECEIVE_BUFFER_AT_REST_BYTES &&
       MBEDTLS_SSL_OUT_CONTENT_LEN >=
         SC_TLS_SEND_BUFFER_AT_REST_FOR_AN_ALERT_BYTES
     ? 1
     : -1];

static void wipe_and_free(uint8_t* bytes, size_t n) {
  if(bytes == NULL) return;
  mbedtls_platform_zeroize(bytes, n);
  free(bytes);
}

static uint8_t* resized_or_null(uint8_t* old, size_t old_bytes, size_t bytes) {
  uint8_t* resized = malloc(bytes);
  if(resized == NULL) return NULL;
  memcpy(resized, old, old_bytes < bytes ? old_bytes : bytes);
  wipe_and_free(old, old_bytes);
  return resized;
}

static int32_t resize_the_receive_buffer(sc_tls_buffers* buffers,
                                         mbedtls_ssl_context* ssl,
                                         size_t bytes) {
  uint8_t* old = ssl->MBEDTLS_PRIVATE(in_buf);
  ptrdiff_t counter = ssl->MBEDTLS_PRIVATE(in_ctr) - old;
  ptrdiff_t header = ssl->MBEDTLS_PRIVATE(in_hdr) - old;
  ptrdiff_t length = ssl->MBEDTLS_PRIVATE(in_len) - old;
  ptrdiff_t iv = ssl->MBEDTLS_PRIVATE(in_iv) - old;
  ptrdiff_t message = ssl->MBEDTLS_PRIVATE(in_msg) - old;
  uint8_t* resized = resized_or_null(old, buffers->receive_bytes, bytes);
  if(resized == NULL) return -1;
  ssl->MBEDTLS_PRIVATE(in_buf) = resized;
  ssl->MBEDTLS_PRIVATE(in_ctr) = resized + counter;
  ssl->MBEDTLS_PRIVATE(in_hdr) = resized + header;
  ssl->MBEDTLS_PRIVATE(in_len) = resized + length;
  ssl->MBEDTLS_PRIVATE(in_iv) = resized + iv;
  ssl->MBEDTLS_PRIVATE(in_msg) = resized + message;
  buffers->receive_bytes = bytes;
  return 0;
}

static int32_t resize_the_send_buffer(sc_tls_buffers* buffers,
                                      mbedtls_ssl_context* ssl, size_t bytes) {
  uint8_t* old = ssl->MBEDTLS_PRIVATE(out_buf);
  ptrdiff_t counter = ssl->MBEDTLS_PRIVATE(out_ctr) - old;
  ptrdiff_t header = ssl->MBEDTLS_PRIVATE(out_hdr) - old;
  ptrdiff_t length = ssl->MBEDTLS_PRIVATE(out_len) - old;
  ptrdiff_t iv = ssl->MBEDTLS_PRIVATE(out_iv) - old;
  ptrdiff_t message = ssl->MBEDTLS_PRIVATE(out_msg) - old;
  uint8_t* resized = resized_or_null(old, buffers->send_bytes, bytes);
  if(resized == NULL) return -1;
  ssl->MBEDTLS_PRIVATE(out_buf) = resized;
  ssl->MBEDTLS_PRIVATE(out_ctr) = resized + counter;
  ssl->MBEDTLS_PRIVATE(out_hdr) = resized + header;
  ssl->MBEDTLS_PRIVATE(out_len) = resized + length;
  ssl->MBEDTLS_PRIVATE(out_iv) = resized + iv;
  ssl->MBEDTLS_PRIVATE(out_msg) = resized + message;
  buffers->send_bytes = bytes;
  return 0;
}

void sc_tls_buffers_begin_after_setup(sc_tls_buffers* buffers,
                                      mbedtls_ssl_context* ssl) {
  memset(buffers, 0, sizeof *buffers);
  buffers->receive_bytes = MBEDTLS_SSL_IN_CONTENT_LEN;
  buffers->send_bytes = MBEDTLS_SSL_OUT_CONTENT_LEN;
  (void)resize_the_receive_buffer(buffers, ssl,
                                  SC_TLS_RECEIVE_BUFFER_AT_REST_BYTES);
}

static size_t offset_of(const mbedtls_ssl_context* ssl, const uint8_t* at) {
  return (size_t)(at - ssl->MBEDTLS_PRIVATE(in_buf));
}

static int32_t hold_the_record_whose_header_is_read(sc_tls_buffers* buffers,
                                                    mbedtls_ssl_context* ssl) {
  const uint8_t* header = ssl->MBEDTLS_PRIVATE(in_hdr);
  size_t record_bytes =
    RECORD_HEADER_BYTES +
    ((size_t)header[RECORD_LENGTH_AT] << 8 | header[RECORD_LENGTH_AT + 1]);
  bool is_refused_by_mbedtls_as_too_long = record_bytes > LONGEST_RECORD_BYTES;
  size_t needed = offset_of(ssl, header) + record_bytes;
  if(needed <= buffers->receive_bytes || is_refused_by_mbedtls_as_too_long)
    return 0;
  return resize_the_receive_buffer(buffers, ssl, needed);
}

static int32_t take_the_header_byte_held_or_receive(sc_tls_buffers* buffers,
                                                    const sc_tls_bio* bio,
                                                    uint8_t* into, size_t n) {
  if(buffers->is_header_byte_held_until_memory_for_its_record == false)
    return bio->receive(bio->context, into, n);
  into[0] = buffers->held_header_byte;
  return 1;
}

static int32_t receive_header_bytes(sc_tls_buffers* buffers,
                                    mbedtls_ssl_context* ssl,
                                    const sc_tls_bio* bio, size_t at,
                                    size_t n) {
  if(at + n > buffers->receive_bytes &&
     resize_the_receive_buffer(buffers, ssl, at + n) != 0)
    return SC_TLS_AGAIN;
  uint8_t* into = ssl->MBEDTLS_PRIVATE(in_buf) + at;
  int32_t got = take_the_header_byte_held_or_receive(buffers, bio, into, n);
  if(got <= 0 || (size_t)got < n) return got;
  uint8_t last_header_byte = into[n - 1];
  bool is_held = hold_the_record_whose_header_is_read(buffers, ssl) == 0;
  buffers->is_header_byte_held_until_memory_for_its_record = is_held == false;
  buffers->held_header_byte = last_header_byte;
  if(is_held) return got;
  return got == 1 ? SC_TLS_AGAIN : got - 1;
}

int32_t sc_tls_buffers_receive_growing_at_a_records_header(
  sc_tls_buffers* buffers, mbedtls_ssl_context* ssl, const sc_tls_bio* bio,
  uint8_t* read_into, size_t n) {
  size_t at = offset_of(ssl, read_into);
  bool is_the_header_asked_for =
    ssl->MBEDTLS_PRIVATE(in_left) + n == RECORD_HEADER_BYTES;
  if(is_the_header_asked_for)
    return receive_header_bytes(buffers, ssl, bio, at, n);
  if(at + n > buffers->receive_bytes) return SC_TLS_BROKEN;
  return bio->receive(bio->context, read_into, n);
}

static size_t send_bytes_needed_for(const mbedtls_ssl_context* ssl, size_t n) {
  size_t content =
    n < MBEDTLS_SSL_OUT_CONTENT_LEN ? n : MBEDTLS_SSL_OUT_CONTENT_LEN;
  size_t before_the_content =
    (size_t)(ssl->MBEDTLS_PRIVATE(out_msg) - ssl->MBEDTLS_PRIVATE(out_buf));
  int expansion = mbedtls_ssl_get_record_expansion(ssl);
  return before_the_content + content + (expansion > 0 ? (size_t)expansion : 0);
}

int32_t sc_tls_buffers_hold_a_write(sc_tls_buffers* buffers,
                                    mbedtls_ssl_context* ssl, size_t n) {
  size_t needed = send_bytes_needed_for(ssl, n);
  if(needed <= buffers->send_bytes) return 0;
  return resize_the_send_buffer(buffers, ssl, needed);
}

void sc_tls_buffers_rest_after_all_is_read(sc_tls_buffers* buffers,
                                           mbedtls_ssl_context* ssl) {
  bool is_received_text_held =
    ssl->MBEDTLS_PRIVATE(in_left) != 0 || ssl->MBEDTLS_PRIVATE(in_offt) != NULL;
  if(is_received_text_held == false &&
     buffers->receive_bytes > SC_TLS_RECEIVE_BUFFER_AT_REST_BYTES)
    (void)resize_the_receive_buffer(buffers, ssl,
                                    SC_TLS_RECEIVE_BUFFER_AT_REST_BYTES);
  if(ssl->MBEDTLS_PRIVATE(out_left) == 0 &&
     buffers->send_bytes > SC_TLS_SEND_BUFFER_AT_REST_FOR_AN_ALERT_BYTES)
    (void)resize_the_send_buffer(buffers, ssl,
                                 SC_TLS_SEND_BUFFER_AT_REST_FOR_AN_ALERT_BYTES);
}

void sc_tls_buffers_end_before_the_session(sc_tls_buffers* buffers,
                                           mbedtls_ssl_context* ssl) {
  wipe_and_free(ssl->MBEDTLS_PRIVATE(in_buf), buffers->receive_bytes);
  wipe_and_free(ssl->MBEDTLS_PRIVATE(out_buf), buffers->send_bytes);
  ssl->MBEDTLS_PRIVATE(in_buf) = NULL;
  ssl->MBEDTLS_PRIVATE(out_buf) = NULL;
}
