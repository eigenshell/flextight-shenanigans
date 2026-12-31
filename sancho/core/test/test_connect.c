/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sancho.h"
#include "sc_internal.h"
#include "test/ftest.h"

#define SCANNER_ID_READS_WHILE_WRITING 1000000u

static const uint8_t FIRST_SCANNER_ID[SC_SCANNER_ID_LENGTH + 1] = "AAAAAAAAAA";
static const uint8_t SECOND_SCANNER_ID[SC_SCANNER_ID_LENGTH + 1] = "BBBBBBBBBB";

static void test_an_open_that_finds_the_loader_forgets_the_scanner_id(void) {
  char scanner_id[SC_SCANNER_ID_LENGTH + 1];
  sc_keep_scanner_id_read_once(FIRST_SCANNER_ID);
  CHECK(sc_copy_kept_scanner_id(scanner_id));
  scanner_info loader =
    sc_find_and_open_scanner(SC_PREFER_MICROCODE, NULL, NULL);
  CHECK(loader.device_handle != IO_NO_SCANNER && loader.is_loader == 1);
  CHECK(sc_copy_kept_scanner_id(scanner_id) == false);
  sc_close_scanner(&loader);
}

static bool does_it_read(bool is_known, const char* scanner_id,
                         const uint8_t* expected) {
  return is_known && memcmp(scanner_id, expected, SC_SCANNER_ID_LENGTH) == 0;
}

static void test_only_two_reads_that_agree_replace_the_scanner_id(void) {
  char kept[SC_SCANNER_ID_LENGTH + 1];
  char read_twice[SC_SCANNER_ID_LENGTH + 1];
  sc_keep_scanner_id_read_once(FIRST_SCANNER_ID);
  CHECK(does_it_read(sc_copy_kept_scanner_id(kept), kept, FIRST_SCANNER_ID));
  CHECK(sc_copy_scanner_id_read_twice(read_twice) == false &&
        read_twice[0] == '\0');
  sc_keep_scanner_id_if_both_reads_agree(FIRST_SCANNER_ID, SECOND_SCANNER_ID);
  CHECK(sc_copy_scanner_id_read_twice(read_twice) == false);
  CHECK(sc_copy_kept_scanner_id(kept) == false);
  sc_keep_scanner_id_if_both_reads_agree(SECOND_SCANNER_ID, SECOND_SCANNER_ID);
  CHECK(does_it_read(sc_copy_scanner_id_read_twice(read_twice), read_twice,
                     SECOND_SCANNER_ID));
  sc_keep_scanner_id_if_both_reads_agree(SECOND_SCANNER_ID, FIRST_SCANNER_ID);
  CHECK(does_it_read(sc_copy_scanner_id_read_twice(read_twice), read_twice,
                     SECOND_SCANNER_ID));
  CHECK(does_it_read(sc_copy_kept_scanner_id(kept), kept, SECOND_SCANNER_ID));
}

static bool g_is_reading;

static void* write_two_scanner_ids_in_turn(void* unused) {
  (void)unused;
  bool is_second = false;
  while(__atomic_load_n(&g_is_reading, __ATOMIC_ACQUIRE) == true) {
    sc_keep_scanner_id_read_once(is_second ? SECOND_SCANNER_ID
                                           : FIRST_SCANNER_ID);
    is_second = is_second == false;
  }
  return NULL;
}

static bool is_one_whole_scanner_id(const char* scanner_id) {
  return memcmp(scanner_id, FIRST_SCANNER_ID, SC_SCANNER_ID_LENGTH) == 0 ||
         memcmp(scanner_id, SECOND_SCANNER_ID, SC_SCANNER_ID_LENGTH) == 0;
}

static void test_a_reader_never_sees_two_scanner_ids_mixed(void) {
  sc_keep_scanner_id_read_once(FIRST_SCANNER_ID);
  __atomic_store_n(&g_is_reading, true, __ATOMIC_RELEASE);
  pthread_t writer;
  CHECK(pthread_create(&writer, NULL, write_two_scanner_ids_in_turn, NULL) ==
        0);
  uint32_t mixed_reads = 0;
  uint32_t whole_reads = 0;
  for(uint32_t i = 0; i < SCANNER_ID_READS_WHILE_WRITING; i++) {
    char scanner_id[SC_SCANNER_ID_LENGTH + 1];
    if(sc_copy_kept_scanner_id(scanner_id) == false) continue;
    if(is_one_whole_scanner_id(scanner_id) == true) {
      whole_reads++;
    } else {
      mixed_reads++;
    }
  }
  __atomic_store_n(&g_is_reading, false, __ATOMIC_RELEASE);
  pthread_join(writer, NULL);
  CHECK(mixed_reads == 0 && whole_reads > 0);
}

int main(void) {
  test_an_open_that_finds_the_loader_forgets_the_scanner_id();
  test_only_two_reads_that_agree_replace_the_scanner_id();
  test_a_reader_never_sees_two_scanner_ids_mixed();
  return TEST_DONE();
}
