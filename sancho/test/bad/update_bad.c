/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stddef.h>
#include <stdlib.h>

int mbedtls_base64_encode(unsigned char* out, size_t size, size_t* length,
                          const unsigned char* in, size_t in_length);

void* update_bad_allocate(size_t size) { return malloc(size); }
int update_bad_encode(unsigned char* out, size_t size, size_t* length,
                      const unsigned char* in, size_t in_length) {
  return mbedtls_base64_encode(out, size, length, in, in_length);
}
