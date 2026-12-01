/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_pico_buffer.h"
#include "test/ftest.h"

static void test_the_first_claim_gets_the_aligned_buffer_and_names_its_owner(
  void) {
  uint8_t* bytes = sc_pico_buffer_claim(SC_PICO_BUFFER_BRIDGE_REQUEST);
  CHECK(bytes != NULL);
  CHECK((uintptr_t)bytes % SC_PICO_BUFFER_ALIGNMENT_FOR_WORD_ACCESS == 0);
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_BRIDGE_REQUEST);
  bytes[0] = 1;
  bytes[SC_PICO_BUFFER_BYTES - 1] = 2;
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_BRIDGE_REQUEST));
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_FREE);
}

static void test_a_claim_while_lent_is_refused_and_keeps_the_owner(void) {
  uint8_t* post = sc_pico_buffer_claim(SC_PICO_BUFFER_MICROCODE_POST);
  CHECK(post != NULL);
  CHECK(sc_pico_buffer_claim(SC_PICO_BUFFER_BRIDGE_REQUEST) == NULL);
  CHECK(sc_pico_buffer_claim(SC_PICO_BUFFER_MICROCODE_UPLOAD) == NULL);
  CHECK(sc_pico_buffer_claim(SC_PICO_BUFFER_MICROCODE_POST) == NULL);
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_MICROCODE_POST);
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_POST));
}

static void test_a_release_by_a_non_owner_is_refused_and_keeps_the_owner(void) {
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_UPLOAD) == false);
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_FREE);
  CHECK(sc_pico_buffer_claim(SC_PICO_BUFFER_MICROCODE_UPLOAD) != NULL);
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_BRIDGE_REQUEST) == false);
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_FREE) == false);
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_MICROCODE_UPLOAD);
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_UPLOAD));
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_FREE);
}

static void test_nobody_claims_as_free(void) {
  CHECK(sc_pico_buffer_claim(SC_PICO_BUFFER_FREE) == NULL);
  CHECK(sc_pico_buffer_owner_of() == SC_PICO_BUFFER_FREE);
}

static void test_every_owner_gets_the_same_bytes_in_turn(void) {
  uint8_t* boot = sc_pico_buffer_claim(SC_PICO_BUFFER_MICROCODE_BOOT_READ);
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_MICROCODE_BOOT_READ));
  uint8_t* bridge = sc_pico_buffer_claim(SC_PICO_BUFFER_BRIDGE_REQUEST);
  CHECK(sc_pico_buffer_release(SC_PICO_BUFFER_BRIDGE_REQUEST));
  CHECK(boot != NULL && boot == bridge);
}

int main(void) {
  test_the_first_claim_gets_the_aligned_buffer_and_names_its_owner();
  test_a_claim_while_lent_is_refused_and_keeps_the_owner();
  test_a_release_by_a_non_owner_is_refused_and_keeps_the_owner();
  test_nobody_claims_as_free();
  test_every_owner_gets_the_same_bytes_in_turn();
  return TEST_DONE();
}
