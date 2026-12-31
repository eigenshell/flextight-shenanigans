/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_record.h"
#include "test/flash_ram.h"
#include "test/ftest.h"

#define ZLIB_CRC32_OF_COPY_A_HEADER_0_TO_15_AND_ONE 0xdfcba283u
#define CATALOGUE_CRC32_OF_123456789 0xcbf43926u
#define LONG_PAYLOAD_BYTES 3000
#define LONG_RECORD_PAGES                                               \
  ((SC_RECORD_HEADER_BYTES + LONG_PAYLOAD_BYTES + FLASH_RAM_PAGE - 1) / \
   FLASH_RAM_PAGE)

static flash_ram g_ram;
static sc_flash g_flash;
static sc_record g_record;

static void fresh(void) {
  flash_ram_init(&g_ram, &g_flash);
  g_record.flash = &g_flash;
  g_record.offset = 0;
  g_record.copy_bytes = 4096;
}

static uint8_t* copy_bytes(uint32_t copy_index) {
  return g_ram.bytes + g_record.offset + copy_index * g_record.copy_bytes;
}

static uint32_t get_sequence(uint32_t copy_index) {
  const uint8_t* at = copy_bytes(copy_index) + 8;
  return (uint32_t)at[0] |
         ((uint32_t)at[1] << 8) |
         ((uint32_t)at[2] << 16) |
         ((uint32_t)at[3] << 24);
}

static sc_record_found read_text(char* out, uint32_t capacity) {
  uint32_t length = 99;
  sc_record_found found =
    sc_record_read(&g_record, (uint8_t*)out, capacity - 1, &length);
  out[length] = 0;
  if(found != SC_RECORD_FOUND) CHECK(length == 0);
  return found;
}

static int32_t write_text(const char* text) {
  return sc_record_write(&g_record, (const uint8_t*)text,
                         (uint32_t)strlen(text));
}

static void put_copy_by_hand(uint32_t copy_index, uint32_t sequence,
                             const char* text) {
  uint8_t* at = copy_bytes(copy_index);
  uint32_t length = (uint32_t)strlen(text);
  memset(at, 0xFF, g_record.copy_bytes);
  memcpy(at, "SCRD", 4);
  at[4] = 1;
  at[5] = 0;
  at[6] = 0;
  at[7] = 0;
  for(uint32_t i = 0; i < 4; i++) {
    at[8 + i] = (uint8_t)(sequence >> (8 * i));
    at[12 + i] = (uint8_t)(length >> (8 * i));
  }
  memcpy(at + 20, text, length);
  uint32_t crc = sc_record_crc32(0, at, 16);
  crc = sc_record_crc32(crc, at + 20, length);
  for(uint32_t i = 0; i < 4; i++) at[16 + i] = (uint8_t)(crc >> (8 * i));
}

static void test_crc32_matches_the_catalogue_and_chains_in_pieces(void) {
  const uint8_t* digits = (const uint8_t*)"123456789";
  CHECK(sc_record_crc32(0, digits, 9) == CATALOGUE_CRC32_OF_123456789);
  uint32_t crc = sc_record_crc32(0, digits, 4);
  CHECK(sc_record_crc32(crc, digits + 4, 5) == CATALOGUE_CRC32_OF_123456789);
  CHECK(sc_record_crc32(0, digits, 0) == 0);
}

static void test_place_must_fit_sectors_pages_and_the_region(void) {
  fresh();
  CHECK(sc_record_fits(&g_record));
  CHECK(sc_record_capacity(&g_record) == 4096 - SC_RECORD_HEADER_BYTES);
  sc_record bad = g_record;
  bad.offset = 100;
  CHECK(sc_record_fits(&bad) == false);
  bad = g_record;
  bad.copy_bytes = 1000;
  CHECK(sc_record_fits(&bad) == false);
  CHECK(sc_record_capacity(&bad) == 0);
  bad = g_record;
  bad.offset = FLASH_RAM_BYTES - 4096;
  CHECK(sc_record_fits(&bad) == false);
  bad.offset = FLASH_RAM_BYTES - 8192;
  CHECK(sc_record_fits(&bad));
  bad.offset = 0xFFFFF000u;
  CHECK(sc_record_fits(&bad) == false);
  bad.offset = 0x10000;
  bad.copy_bytes = 68 * 1024;
  CHECK(sc_record_fits(&bad));
  CHECK(sc_record_capacity(&bad) >= 65536 + 64);
  sc_flash big_pages = g_flash;
  big_pages.page_bytes = 512;
  bad = g_record;
  bad.flash = &big_pages;
  CHECK(sc_record_fits(&bad) == false);
  CHECK(write_text("x") == 0);
  CHECK(sc_record_write(&bad, (const uint8_t*)"x", 1) == -1);
}

static void test_header_bytes_are_magic_format_sequence_length_crc(void) {
  fresh();
  char text[64];
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  CHECK(write_text("one") == 0);
  static const uint8_t header[16] = {'S', 'C', 'R', 'D', 1, 0, 0, 0,
                                     1,   0,   0,   0,   3, 0, 0, 0};
  CHECK(memcmp(copy_bytes(0), header, sizeof header) == 0);
  const uint8_t* crc = copy_bytes(0) + 16;
  CHECK(crc[0] == (ZLIB_CRC32_OF_COPY_A_HEADER_0_TO_15_AND_ONE & 0xFF));
  CHECK(crc[1] == ((ZLIB_CRC32_OF_COPY_A_HEADER_0_TO_15_AND_ONE >> 8) & 0xFF));
  CHECK(crc[2] == ((ZLIB_CRC32_OF_COPY_A_HEADER_0_TO_15_AND_ONE >> 16) & 0xFF));
  CHECK(crc[3] == (ZLIB_CRC32_OF_COPY_A_HEADER_0_TO_15_AND_ONE >> 24));
  CHECK(memcmp(copy_bytes(0) + 20, "one", 3) == 0);
  CHECK(copy_bytes(0)[23] == 0xFF);
  CHECK(copy_bytes(1)[0] == 0xFF);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "one") == 0);
  CHECK(write_text("") == 0);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "") == 0);
  CHECK(g_ram.has_overprogram == false);
}

static void test_newest_valid_copy_wins_by_sequence_even_across_wrap(void) {
  fresh();
  char text[64];
  CHECK(write_text("first") == 0);
  CHECK(write_text("second") == 0);
  CHECK(write_text("third") == 0);
  CHECK(get_sequence(0) == 3);
  CHECK(get_sequence(1) == 2);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "third") == 0);
  CHECK(g_ram.has_overprogram == false);

  fresh();
  put_copy_by_hand(0, 7, "seven");
  put_copy_by_hand(1, 8, "eight");
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "eight") == 0);
  put_copy_by_hand(0, 9, "nine");
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "nine") == 0);

  fresh();
  put_copy_by_hand(0, 0xFFFFFFFFu, "old");
  put_copy_by_hand(1, 0, "new");
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "new") == 0);
  CHECK(write_text("newer") == 0);
  CHECK(get_sequence(0) == 1);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "newer") == 0);
}

static void test_power_cut_mid_write_keeps_the_old_record(void) {
  char text[LONG_PAYLOAD_BYTES + 1];
  uint8_t copy_a[4096];

  char text_longer_than_half_a_page[201];
  memset(text_longer_than_half_a_page, 'n', 200);
  text_longer_than_half_a_page[200] = 0;
  fresh();
  CHECK(write_text("old") == 0);
  memcpy(copy_a, copy_bytes(0), sizeof copy_a);
  g_ram.programs_before_cut_or_no_cut = 0;
  CHECK(write_text(text_longer_than_half_a_page) == -1);
  flash_ram_reboot(&g_ram);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "old") == 0);
  CHECK(memcmp(copy_a, copy_bytes(0), sizeof copy_a) == 0);
  CHECK(write_text(text_longer_than_half_a_page) == 0);
  CHECK(memcmp(copy_a, copy_bytes(0), sizeof copy_a) == 0);
  CHECK(get_sequence(1) == 2);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, text_longer_than_half_a_page) == 0);

  fresh();
  CHECK(write_text("old") == 0);
  CHECK(write_text("older-copy-goes") == 0);
  g_ram.erases_before_cut_or_no_cut = 0;
  CHECK(write_text("lost") == -1);
  flash_ram_reboot(&g_ram);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "older-copy-goes") == 0);

  for(int32_t cut = 0; cut < LONG_RECORD_PAGES; cut++) {
    fresh();
    char long_text[LONG_PAYLOAD_BYTES + 1];
    for(uint32_t i = 0; i < LONG_PAYLOAD_BYTES; i++)
      long_text[i] = (char)('a' + i % 26);
    long_text[LONG_PAYLOAD_BYTES] = 0;
    CHECK(write_text("kept") == 0);
    memcpy(copy_a, copy_bytes(0), sizeof copy_a);
    g_ram.programs_before_cut_or_no_cut = cut;
    CHECK(write_text(long_text) == -1);
    flash_ram_reboot(&g_ram);
    CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
    CHECK(strcmp(text, "kept") == 0);
    CHECK(memcmp(copy_a, copy_bytes(0), sizeof copy_a) == 0);
    CHECK(write_text(long_text) == 0);
    CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
    CHECK(strcmp(text, long_text) == 0);
    CHECK(g_ram.has_overprogram == false);
  }
}

static void test_damaged_copy_falls_back_to_the_other(void) {
  char text[64];
  fresh();
  CHECK(write_text("alpha") == 0);
  CHECK(write_text("beta") == 0);
  copy_bytes(1)[21] ^= 0x01;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
  CHECK(write_text("gamma") == 0);
  CHECK(get_sequence(1) == 2);
  CHECK(memcmp(copy_bytes(0) + 20, "alpha", 5) == 0);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "gamma") == 0);
  copy_bytes(1)[12] = 0xFF;
  copy_bytes(1)[13] = 0xFF;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
  copy_bytes(0)[0] = 'X';
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  fresh();
  CHECK(write_text("alpha") == 0);
  copy_bytes(0)[4] = 2;
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  fresh();
  CHECK(write_text("alpha") == 0);
  copy_bytes(0)[19] ^= 0x80;
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
}

static void test_too_long_payload_or_failing_flash_fails(void) {
  char text[64];
  static uint8_t big[4096];
  fresh();
  memset(big, 'z', sizeof big);
  CHECK(sc_record_write(&g_record, big, 4096 - SC_RECORD_HEADER_BYTES) == 0);
  CHECK(sc_record_write(&g_record, big, 4096 - SC_RECORD_HEADER_BYTES + 1) ==
        -1);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FAILED);
  CHECK(sc_record_write(&g_record, NULL, 1) == -1);
  fresh();
  CHECK(write_text("alpha") == 0);
  g_ram.is_read_failing = true;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FAILED);
  CHECK(write_text("beta") == -1);
  g_ram.is_read_failing = false;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
}

static void test_read_reads_and_checks_the_payload_once(void) {
  char text[64];
  fresh();
  CHECK(write_text("alpha") == 0);
  g_ram.read_bytes = 0;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(g_ram.read_bytes == 2 * SC_RECORD_HEADER_BYTES + 5);
}

static void test_a_glitch_in_the_payload_read_is_never_handed_on(void) {
  char text[64];
  fresh();
  CHECK(write_text("alpha") == 0);
  CHECK(write_text("beta") == 0);
  g_ram.reads_before_glitch_or_no_glitch = 2;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
  fresh();
  CHECK(write_text("alpha") == 0);
  g_ram.reads_before_glitch_or_no_glitch = 2;
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
}

static void test_wipe_erases_both_copies_and_nothing_around(void) {
  char text[64];
  fresh();
  g_record.offset = 0x10000;
  memset(g_ram.bytes, 0x5A, 0x10000);
  memset(g_ram.bytes + 0x10000 + 2 * 4096, 0x5A, 4096);
  CHECK(write_text("alpha") == 0);
  CHECK(write_text("beta") == 0);
  CHECK(sc_record_wipe(&g_record) == 0);
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  for(uint32_t i = 0; i < 2 * 4096; i++) CHECK(copy_bytes(0)[i] == 0xFF);
  CHECK(g_ram.bytes[0xFFFF] == 0x5A);
  CHECK(g_ram.bytes[0x10000 + 2 * 4096] == 0x5A);
  CHECK(write_text("again") == 0);
  CHECK(get_sequence(0) == 1);
}

static void test_wipe_if_stored_leaves_flash_without_a_record_alone(void) {
  char text[64];
  fresh();
  memset(g_ram.bytes, 0x5A, 2 * 4096);
  CHECK(sc_record_wipe_if_stored(&g_record) == 0);
  CHECK(g_ram.erase_calls == 0);
  CHECK(g_ram.bytes[0] == 0x5A);
  fresh();
  CHECK(write_text("alpha") == 0);
  CHECK(sc_record_wipe_if_stored(&g_record) == 0);
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
}

static void test_locate_points_at_the_newest_payload_in_place(void) {
  uint32_t at = 99;
  uint32_t length = 99;
  fresh();
  CHECK(sc_record_locate(&g_record, &at, &length) == SC_RECORD_EMPTY);
  CHECK(at == 0 && length == 0);
  CHECK(write_text("first") == 0);
  CHECK(write_text("second") == 0);
  CHECK(sc_record_locate(&g_record, &at, &length) == SC_RECORD_FOUND);
  CHECK(at == g_record.copy_bytes + SC_RECORD_HEADER_BYTES);
  CHECK(length == 6 && memcmp(g_ram.bytes + at, "second", 6) == 0);
  sc_record bad = g_record;
  bad.offset = 100;
  CHECK(sc_record_locate(&bad, &at, &length) == SC_RECORD_FAILED);
  CHECK(at == 0 && length == 0);
}

static void test_a_payload_written_in_two_reads_back_as_one(void) {
  static const char FIRST[] =
    "the first part, so the split falls inside "
    "the first page: 0123456789";
  static const char THEN[] = " and the part after it";
  char both[sizeof FIRST + sizeof THEN];
  snprintf(both, sizeof both, "%s%s", FIRST, THEN);
  fresh();
  CHECK(sc_record_write_in_two(&g_record, (const uint8_t*)FIRST,
                               (uint32_t)strlen(FIRST), (const uint8_t*)THEN,
                               (uint32_t)strlen(THEN)) == 0);
  char got[256];
  CHECK(read_text(got, sizeof got) == SC_RECORD_FOUND);
  CHECK(strcmp(got, both) == 0);
  uint8_t in_two[512];
  memcpy(in_two, copy_bytes(0), sizeof in_two);
  fresh();
  CHECK(write_text(both) == 0);
  CHECK(memcmp(in_two, copy_bytes(0), sizeof in_two) == 0);
}

#define STREAM_COPY_BYTES (3 * FLASH_RAM_SECTOR)
#define STREAM_PAYLOAD_BYTES 9000
#define STREAM_REGION_BYTES (2 * STREAM_COPY_BYTES)

static uint8_t g_stream_payload[STREAM_PAYLOAD_BYTES];

static void fresh_for_streams(void) {
  fresh();
  g_record.copy_bytes = STREAM_COPY_BYTES;
  for(uint32_t i = 0; i < STREAM_PAYLOAD_BYTES; i++)
    g_stream_payload[i] = (uint8_t)(i * 7 + i / 251);
}

static int32_t write_in_pieces_of(uint32_t piece_bytes) {
  sc_record_writer writer;
  if(sc_record_write_start(&writer, &g_record) != 0) return -1;
  for(uint32_t at = 0; at < STREAM_PAYLOAD_BYTES; at += piece_bytes) {
    uint32_t piece = STREAM_PAYLOAD_BYTES - at;
    if(piece > piece_bytes) piece = piece_bytes;
    if(sc_record_write_add(&writer, g_stream_payload + at, piece) != 0) {
      sc_record_write_abort(&writer);
      return -1;
    }
  }
  return sc_record_write_finish(&writer);
}

static bool reads_back_the_stream_payload(void) {
  static uint8_t got[STREAM_PAYLOAD_BYTES];
  uint32_t length = 0;
  if(sc_record_read(&g_record, got, sizeof got, &length) != SC_RECORD_FOUND)
    return false;
  return length == STREAM_PAYLOAD_BYTES &&
         memcmp(got, g_stream_payload, STREAM_PAYLOAD_BYTES) == 0;
}

static void test_any_piece_size_writes_the_same_bytes_as_one_call(void) {
  static uint8_t one_call[STREAM_REGION_BYTES];
  static const uint32_t PIECES[] = {1, 7, 235, 236, 255, 256, 257, 4096, 9000};
  fresh_for_streams();
  CHECK(sc_record_write(&g_record, g_stream_payload, STREAM_PAYLOAD_BYTES) ==
        0);
  memcpy(one_call, copy_bytes(0), sizeof one_call);
  for(uint32_t i = 0; i < sizeof PIECES / sizeof PIECES[0]; i++) {
    fresh_for_streams();
    CHECK(write_in_pieces_of(PIECES[i]) == 0);
    CHECK(memcmp(one_call, copy_bytes(0), sizeof one_call) == 0);
    CHECK(reads_back_the_stream_payload());
  }
}

static void test_each_sector_is_erased_just_before_its_first_write(void) {
  sc_record_writer writer;
  fresh_for_streams();
  memset(copy_bytes(0), 0x5A, STREAM_COPY_BYTES);
  CHECK(sc_record_write_start(&writer, &g_record) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 256 - 20) == 0);
  CHECK(g_ram.erase_calls == 0 && g_ram.program_calls == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload + 236, 255) == 0);
  CHECK(g_ram.erase_calls == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload + 491, 1) == 0);
  CHECK(g_ram.erase_calls == 1 && g_ram.program_calls == 1);
  CHECK(copy_bytes(0)[4096] == 0x5A);
  CHECK(sc_record_write_add(&writer, g_stream_payload + 492, 4096 - 492) == 0);
  CHECK(g_ram.erase_calls == 1);
  CHECK(sc_record_write_add(&writer, g_stream_payload + 4096, 256) == 0);
  CHECK(g_ram.erase_calls == 2);
  CHECK(copy_bytes(0)[2 * 4096] == 0x5A);
  CHECK(sc_record_write_add(&writer, g_stream_payload + 4352, 100) == 0);
  CHECK(sc_record_write_finish(&writer) == 0);
  CHECK(g_ram.erase_calls == 2);
  CHECK(copy_bytes(0)[2 * 4096] == 0x5A);
  CHECK(copy_bytes(0)[0] == 'S');

  fresh_for_streams();
  CHECK(sc_record_write_start(&writer, &g_record) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 10) == 0);
  CHECK(sc_record_write_finish(&writer) == 0);
  CHECK(g_ram.erase_calls == 1 && g_ram.program_calls == 1);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 1) == -1);
  CHECK(sc_record_write_finish(&writer) == -1);
}

static void check_the_kept_copy_stays(const uint8_t* kept_copy) {
  char text[64];
  flash_ram_reboot(&g_ram);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "kept") == 0);
  CHECK(memcmp(kept_copy, copy_bytes(0), STREAM_COPY_BYTES) == 0);
}

static void test_a_streamed_cut_at_every_page_keeps_the_old_copy(void) {
  static uint8_t kept_copy[STREAM_COPY_BYTES];
  uint32_t pages = (20 + STREAM_PAYLOAD_BYTES + 255) / 256;
  for(int32_t cut = 0; cut < (int32_t)pages; cut++) {
    fresh_for_streams();
    CHECK(write_text("kept") == 0);
    memcpy(kept_copy, copy_bytes(0), sizeof kept_copy);
    g_ram.programs_before_cut_or_no_cut = cut;
    CHECK(write_in_pieces_of(100) == -1);
    check_the_kept_copy_stays(kept_copy);
    CHECK(write_in_pieces_of(100) == 0);
    CHECK(reads_back_the_stream_payload());
    CHECK(g_ram.has_overprogram == false);
  }
  for(int32_t cut = 0; cut < 3; cut++) {
    fresh_for_streams();
    CHECK(write_text("kept") == 0);
    memcpy(kept_copy, copy_bytes(0), sizeof kept_copy);
    g_ram.erases_before_cut_or_no_cut = cut;
    CHECK(write_in_pieces_of(1000) == -1);
    check_the_kept_copy_stays(kept_copy);
  }
}

static void test_abort_short_and_long_writes_keep_the_old_copy(void) {
  static uint8_t kept_copy[STREAM_COPY_BYTES];
  sc_record_writer writer;
  fresh_for_streams();
  CHECK(write_text("kept") == 0);
  memcpy(kept_copy, copy_bytes(0), sizeof kept_copy);

  CHECK(sc_record_write_start(&writer, &g_record) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 5000) == 0);
  sc_record_write_abort(&writer);
  CHECK(sc_record_write_finish(&writer) == -1);
  check_the_kept_copy_stays(kept_copy);

  CHECK(sc_record_write_start(&writer, &g_record) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 3000) == 0);
  check_the_kept_copy_stays(kept_copy);

  uint32_t capacity = sc_record_capacity(&g_record);
  CHECK(sc_record_write_start(&writer, &g_record) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 5000) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, capacity - 4999) == -1);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 1) == -1);
  CHECK(sc_record_write_finish(&writer) == -1);
  check_the_kept_copy_stays(kept_copy);

  CHECK(write_in_pieces_of(333) == 0);
  CHECK(reads_back_the_stream_payload());
  CHECK(get_sequence(1) == 2);
}

static void test_a_program_that_lands_other_bytes_is_never_made_valid(void) {
  static uint8_t kept_copy[STREAM_COPY_BYTES];
  sc_record_writer writer;
  fresh_for_streams();
  CHECK(write_text("kept") == 0);
  memcpy(kept_copy, copy_bytes(0), sizeof kept_copy);
  CHECK(sc_record_write_start(&writer, &g_record) == 0);
  CHECK(sc_record_write_add(&writer, g_stream_payload, 600) == 0);
  copy_bytes(1)[300] ^= 0x10;
  CHECK(sc_record_write_finish(&writer) == -1);
  check_the_kept_copy_stays(kept_copy);
  CHECK(copy_bytes(1)[0] == 0xFF);
}

int main(void) {
  test_crc32_matches_the_catalogue_and_chains_in_pieces();
  test_place_must_fit_sectors_pages_and_the_region();
  test_header_bytes_are_magic_format_sequence_length_crc();
  test_newest_valid_copy_wins_by_sequence_even_across_wrap();
  test_power_cut_mid_write_keeps_the_old_record();
  test_damaged_copy_falls_back_to_the_other();
  test_too_long_payload_or_failing_flash_fails();
  test_read_reads_and_checks_the_payload_once();
  test_a_glitch_in_the_payload_read_is_never_handed_on();
  test_wipe_erases_both_copies_and_nothing_around();
  test_wipe_if_stored_leaves_flash_without_a_record_alone();
  test_locate_points_at_the_newest_payload_in_place();
  test_a_payload_written_in_two_reads_back_as_one();
  test_any_piece_size_writes_the_same_bytes_as_one_call();
  test_each_sector_is_erased_just_before_its_first_write();
  test_a_streamed_cut_at_every_page_keeps_the_old_copy();
  test_abort_short_and_long_writes_keep_the_old_copy();
  test_a_program_that_lands_other_bytes_is_never_made_valid();
  return TEST_DONE();
}
