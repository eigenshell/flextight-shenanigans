/* SPDX-License-Identifier: GPL-2.0-or-later */
/* contract.sh's negative sample for update/ (make contract): heap, and
 * mbedTLS past its PSA. Never linked. */
#include <stddef.h>
#include <stdlib.h>

int mbedtls_base64_encode(unsigned char* out, size_t size, size_t* length,
                          const unsigned char* in, size_t in_length);

/* each call in a function of its own so none is optimised away */
void* update_bad_allocate(size_t size) { return malloc(size); }
int update_bad_encode(unsigned char* out, size_t size, size_t* length,
                      const unsigned char* in, size_t in_length) {
  return mbedtls_base64_encode(out, size, length, in, in_length);
}
