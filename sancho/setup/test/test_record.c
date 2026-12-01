/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_record: the header bytes and the CRC (pinned against zlib), the
 * newest valid copy wins (sequence order, also across the wrap), a
 * write goes to the older or broken copy, a power cut mid-write keeps
 * the old record, CRC damage falls back, wipe. On a RAM flash with NOR
 * rules (flash_ram.h). */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sc_record.h"
#include "test/flash_ram.h"
#include "test/ftest.h"

/* zlib.crc32 of the 16 header bytes of copy A's first write of "one"
 * (sequence 1, length 3) and "one" itself (Python, 2026-11-26) */
#define ONE_CRC 0xdfcba283u
/* the CRC-32 check value of "123456789" (every CRC-32 catalogue) */
#define CHECK_CRC 0xcbf43926u
/* a payload spanning several program pages */
#define LONG_BYTES 3000

static flash_ram g_ram;
static sc_flash g_flash;
static sc_record g_record;

static void fresh(void) {
  flash_ram_init(&g_ram, &g_flash);
  g_record.flash = &g_flash;
  g_record.offset = 0;
  g_record.copy_bytes = 4096;
}

/* copy (0 = A, 1 = B)'s first byte in the RAM flash */
static uint8_t* copy_bytes(uint32_t copy) {
  return g_ram.bytes + g_record.offset + copy * g_record.copy_bytes;
}

static uint32_t get_sequence(uint32_t copy) {
  const uint8_t* at = copy_bytes(copy) + 8;
  return (uint32_t)at[0] |
         ((uint32_t)at[1] << 8) |
         ((uint32_t)at[2] << 16) |
         ((uint32_t)at[3] << 24);
}

/* reads the record as text into out; returns what it found */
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

/* a copy built by hand (not by sc_record_write): its header as the
 * table in sc_record.h says, CRC by zlib's rule */
static void put_copy(uint32_t copy, uint32_t sequence, const char* text) {
  uint8_t* at = copy_bytes(copy);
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

static void test_crc(void) {
  const uint8_t* digits = (const uint8_t*)"123456789";
  CHECK(sc_record_crc32(0, digits, 9) == CHECK_CRC);
  /* in pieces: the same */
  uint32_t crc = sc_record_crc32(0, digits, 4);
  CHECK(sc_record_crc32(crc, digits + 4, 5) == CHECK_CRC);
  CHECK(sc_record_crc32(0, digits, 0) == 0);
}

static void test_fits(void) {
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
  /* Part C's scanner section: 2 x 68 KiB at 0x10000 (plan S2) */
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

static void test_header_bytes(void) {
  fresh();
  char text[64];
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  CHECK(write_text("one") == 0);
  static const uint8_t header[16] = {'S', 'C', 'R', 'D', 1, 0, 0, 0,
                                     1,   0,   0,   0,   3, 0, 0, 0};
  CHECK(memcmp(copy_bytes(0), header, sizeof header) == 0);
  const uint8_t* crc = copy_bytes(0) + 16;
  CHECK(crc[0] == (ONE_CRC & 0xFF));
  CHECK(crc[1] == ((ONE_CRC >> 8) & 0xFF));
  CHECK(crc[2] == ((ONE_CRC >> 16) & 0xFF));
  CHECK(crc[3] == (ONE_CRC >> 24));
  CHECK(memcmp(copy_bytes(0) + 20, "one", 3) == 0);
  /* the rest of the page stays erased, copy B is untouched */
  CHECK(copy_bytes(0)[23] == 0xFF);
  CHECK(copy_bytes(1)[0] == 0xFF);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "one") == 0);
  /* an empty payload is a record too */
  CHECK(write_text("") == 0);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "") == 0);
  CHECK(g_ram.has_overprogram == false);
}

static void test_sequence_order(void) {
  fresh();
  char text[64];
  CHECK(write_text("first") == 0);
  CHECK(write_text("second") == 0);
  CHECK(write_text("third") == 0);
  /* A, B, A: each write goes to the older copy */
  CHECK(get_sequence(0) == 3);
  CHECK(get_sequence(1) == 2);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "third") == 0);
  CHECK(g_ram.has_overprogram == false);

  /* B newer than A only by sequence, not by place */
  fresh();
  put_copy(0, 7, "seven");
  put_copy(1, 8, "eight");
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "eight") == 0);
  put_copy(0, 9, "nine");
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "nine") == 0);

  /* across the wrap: 0 follows 0xFFFFFFFF */
  fresh();
  put_copy(0, 0xFFFFFFFFu, "old");
  put_copy(1, 0, "new");
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "new") == 0);
  CHECK(write_text("newer") == 0);
  CHECK(get_sequence(0) == 1);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "newer") == 0);
}

static void test_power_cut(void) {
  char text[LONG_BYTES + 1];
  uint8_t copy_a[4096];

  /* cut on the first program of the second write (to B): its page
   * lands half, so the new text must be longer than that half */
  char new_text[201];
  memset(new_text, 'n', 200);
  new_text[200] = 0;
  fresh();
  CHECK(write_text("old") == 0);
  memcpy(copy_a, copy_bytes(0), sizeof copy_a);
  g_ram.programs_left = 0;
  CHECK(write_text(new_text) == -1);
  flash_ram_reboot(&g_ram);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "old") == 0);
  CHECK(memcmp(copy_a, copy_bytes(0), sizeof copy_a) == 0);
  /* the next write goes to the broken copy again, then reads */
  CHECK(write_text(new_text) == 0);
  CHECK(memcmp(copy_a, copy_bytes(0), sizeof copy_a) == 0);
  CHECK(get_sequence(1) == 2);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, new_text) == 0);

  /* cut mid-erase of the target */
  fresh();
  CHECK(write_text("old") == 0);
  CHECK(write_text("older-copy-goes") == 0);
  g_ram.erases_left = 0;
  CHECK(write_text("lost") == -1);
  flash_ram_reboot(&g_ram);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "older-copy-goes") == 0);

  /* a long payload cut after two of its pages: torn third page */
  for(uint32_t cut = 0; cut < 12; cut++) {
    fresh();
    char long_text[LONG_BYTES + 1];
    for(uint32_t i = 0; i < LONG_BYTES; i++)
      long_text[i] = (char)('a' + i % 26);
    long_text[LONG_BYTES] = 0;
    CHECK(write_text("kept") == 0);
    memcpy(copy_a, copy_bytes(0), sizeof copy_a);
    /* safe: cut is at most 11 */
    g_ram.programs_left = (int32_t)cut;
    /* 3020 bytes are 12 pages: a cut on any of them fails the write */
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

static void test_crc_damage(void) {
  char text[64];
  fresh();
  CHECK(write_text("alpha") == 0);
  CHECK(write_text("beta") == 0);
  /* a payload bit in the newer copy (B): A is read */
  copy_bytes(1)[21] ^= 0x01;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
  /* the next write repairs B, A stays */
  CHECK(write_text("gamma") == 0);
  CHECK(get_sequence(1) == 2);
  CHECK(memcmp(copy_bytes(0) + 20, "alpha", 5) == 0);
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "gamma") == 0);
  /* the length field: longer than the copy, or just wrong */
  copy_bytes(1)[12] = 0xFF;
  copy_bytes(1)[13] = 0xFF;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
  /* the magic, the format */
  copy_bytes(0)[0] = 'X';
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  fresh();
  CHECK(write_text("alpha") == 0);
  copy_bytes(0)[4] = 2;
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
  /* the CRC field itself */
  fresh();
  CHECK(write_text("alpha") == 0);
  copy_bytes(0)[19] ^= 0x80;
  CHECK(read_text(text, sizeof text) == SC_RECORD_EMPTY);
}

static void test_limits(void) {
  char text[64];
  static uint8_t big[4096];
  fresh();
  memset(big, 'z', sizeof big);
  CHECK(sc_record_write(&g_record, big, 4096 - SC_RECORD_HEADER_BYTES) == 0);
  CHECK(sc_record_write(&g_record, big, 4096 - SC_RECORD_HEADER_BYTES + 1) ==
        -1);
  /* found, but longer than the buffer */
  CHECK(read_text(text, sizeof text) == SC_RECORD_FAILED);
  CHECK(sc_record_write(&g_record, NULL, 1) == -1);
  /* a flash that cannot read */
  fresh();
  CHECK(write_text("alpha") == 0);
  g_ram.is_read_failing = true;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FAILED);
  CHECK(write_text("beta") == -1);
  g_ram.is_read_failing = false;
  CHECK(read_text(text, sizeof text) == SC_RECORD_FOUND);
  CHECK(strcmp(text, "alpha") == 0);
}

static void test_wipe(void) {
  char text[64];
  fresh();
  /* the record at 0x10000, so the bytes around it can be watched */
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

int main(void) {
  test_crc();
  test_fits();
  test_header_bytes();
  test_sequence_order();
  test_power_cut();
  test_crc_damage();
  test_limits();
  test_wipe();
  return TEST_DONE();
}
