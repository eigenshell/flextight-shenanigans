/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "maint.h"
#include "test/ftest.h"

#define PACKET_CAPACITY (MAINT_HEADER_BYTES + MAINT_MAX_DATA_BYTES)

static const unsigned char dword16[4] = {0x10, 0x00, 0x00, 0x00};
static const unsigned char marker[4] = {0x11, 0x22, 0x33, 0x44};
static const unsigned char seek_enable[2] = {0x01, 0x01};

static void test_port_write_to_0x344_wire_bytes(void) {
  static const unsigned char want_io_cdb[10] = {0x3b, 0x01, 0,    0,    0,
                                                0,    0x00, 0x00, 0x0b, 0};
  static const unsigned char want_io_buf[11] = {0x01, 0x03, 0x44, 0x00, 0x00, 0,
                                                0,    0,    0,    0x05, 0x7f};
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_port_write(0x344, 0x7f, cdb, buf, sizeof buf, &e) == 11);
  CHECK(memcmp(cdb, want_io_cdb, 10) == 0);
  CHECK(memcmp(buf, want_io_buf, 11) == 0);
  CHECK(cli_build_port_write(0x342, 0x02, cdb, buf, sizeof buf, &e) == 11);
}

static void test_ports_other_than_0x342_and_0x344_are_refused(void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_port_write(0x340, 0, cdb, buf, sizeof buf, &e) == -1);
  CHECK(cli_build_port_write(0x300, 0, cdb, buf, sizeof buf, &e) == -1);
  CHECK(cli_build_port_write(0x323, 0, cdb, buf, sizeof buf, &e) == -1);
  CHECK(cli_build_port_write(0xf872, 0, cdb, buf, sizeof buf, &e) == -1);
  CHECK(cli_build_port_write(0x346, 0, cdb, buf, sizeof buf, &e) == -1);
  CHECK(cli_build_port_write(0x343, 0, cdb, buf, sizeof buf, &e) == -1);
}

static void test_timing_table_write_wire_bytes(void) {
  static const unsigned char want_mem_cdb[10] = {0x3b, 0x01, 0,    0,    0,
                                                 0,    0x00, 0x00, 0x0e, 0};
  static const unsigned char want_mem_buf[14] = {
    0x01, 0x40, 0x00, 0x76, 0x88, 0, 0, 0, 0, 0x00, 0x10, 0x00, 0x00, 0x00};
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_memory_write(0x4000, 0x7688, dword16, 4, cdb, buf, sizeof buf,
                               &e) == 14);
  CHECK(memcmp(cdb, want_mem_cdb, 10) == 0);
  CHECK(memcmp(buf, want_mem_buf, 14) == 0);
}

static void test_timing_table_runs_from_7640_to_76bb(void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_memory_write(0x4000, 0x7640, dword16, 4, cdb, buf, sizeof buf,
                               &e) == 14);
  CHECK(cli_build_memory_write(0x4000, 0x76b8, dword16, 4, cdb, buf, sizeof buf,
                               &e) == 14);
  CHECK(cli_build_memory_write(0x4000, 0x76b9, dword16, 4, cdb, buf, sizeof buf,
                               &e) == -1);
  CHECK(cli_build_memory_write(0x4000, 0x763f, dword16, 4, cdb, buf, sizeof buf,
                               &e) == -1);
}

static void test_memory_write_outside_segment_size_or_buffer_is_refused(void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  unsigned char big[MAINT_MAX_DATA_BYTES + 1] = {0};
  ft_err e;
  CHECK(cli_build_memory_write(0x3000, 0x7688, dword16, 4, cdb, buf, sizeof buf,
                               &e) == -1);
  CHECK(cli_build_memory_write(0x6108, 0x0000, dword16, 4, cdb, buf, sizeof buf,
                               &e) == -1);
  CHECK(cli_build_memory_write(0x4000, 0x7688, dword16, 0, cdb, buf, sizeof buf,
                               &e) == -1);
  CHECK(cli_build_memory_write(0x4000, 0x7640, big, sizeof big, cdb, buf,
                               sizeof buf, &e) == -1);
  CHECK(cli_build_memory_write(0x4000, 0x7688, dword16, 4, cdb, buf, 13, &e) ==
        -1);
  CHECK(cli_build_port_write(0x344, 0, cdb, buf, 10, &e) == -1);
  CHECK(strlen(e.message) > 0);
}

static void
test_every_packet_is_longer_than_the_header_the_scanner_subtracts_unchecked(
  void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_memory_write(0x4000, 0x7640, dword16, 1, cdb, buf, sizeof buf,
                               &e) == 11);
  CHECK(cdb[8] == 11);
}

static void test_peek_wire_bytes(void) {
  static const unsigned char want_peek_cdb[10] = {0x3c, 0x00, 0x40, 0x00, 0x76,
                                                  0x40, 0x00, 0x00, 0x7c, 0};
  static const unsigned char want_peek_max_cdb[10] = {
    0x3c, 0x00, 0x30, 0x00, 0xfc, 0x00, 0x00, 0x04, 0x00, 0};
  unsigned char cdb[10];
  ft_err e;
  CHECK(cli_build_memory_read(0x4000, 0x7640, 0x7c, cdb, &e) == 0);
  CHECK(memcmp(cdb, want_peek_cdb, 10) == 0);
  CHECK(cli_build_memory_read(0x3000, 0xfc00, MAINT_MAX_PEEK_BYTES, cdb, &e) ==
        0);
  CHECK(memcmp(cdb, want_peek_max_cdb, 10) == 0);
}

static void test_faul_pixs_peek_is_flexcolor_s_own_read(void) {
  static const unsigned char want_flexcolor_faul_pixs_cdb[10] = {
    0x3c, 0x00, 0xe0, 0x00, 0x04, 0x00, 0x00, 0x01, 0x3e, 0};
  unsigned char cdb[10];
  ft_err e;
  CHECK(cli_build_memory_read(0xe000, 0x0400, 0x13e, cdb, &e) == 0);
  CHECK(memcmp(cdb, want_flexcolor_faul_pixs_cdb, 10) == 0);
}

static void test_flash_top_peek_wire_bytes(void) {
  static const unsigned char want_flash_top_cdb[10] = {
    0x3c, 0x00, 0xf0, 0x00, 0xfc, 0x00, 0x00, 0x04, 0x00, 0};
  unsigned char cdb[10];
  ft_err e;
  CHECK(cli_build_memory_read(0xf000, 0xfc00, 0x400, cdb, &e) == 0);
  CHECK(memcmp(cdb, want_flash_top_cdb, 10) == 0);
}

static void test_loader_rom_peek_ends_at_c000_7fff(void) {
  static const unsigned char want_loader_cdb[10] = {
    0x3c, 0x00, 0xc0, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0};
  unsigned char cdb[10];
  ft_err e;
  CHECK(cli_build_memory_read(0xc000, 0x0000, 0x400, cdb, &e) == 0);
  CHECK(memcmp(cdb, want_loader_cdb, 10) == 0);
  CHECK(cli_build_memory_read(0xc000, 0x7c00, 0x400, cdb, &e) == 0);
  CHECK(cli_build_memory_read(0xc000, 0x7c01, 0x400, cdb, &e) == -1);
  CHECK(cli_build_memory_read(0xc000, 0x8000, 0x10, cdb, &e) == -1);
}

static void test_chip_select_0_and_1_windows_and_other_segments_refused(void) {
  unsigned char cdb[10];
  ft_err e;
  CHECK(cli_build_memory_read(0xc800, 0x0000, 0x10, cdb, &e) == -1);
  CHECK(cli_build_memory_read(0xd000, 0x0000, 0x10, cdb, &e) == -1);
  CHECK(cli_build_memory_read(0xd800, 0x0000, 0x10, cdb, &e) == -1);
  CHECK(cli_build_memory_read(0xe800, 0x0000, 0x10, cdb, &e) == -1);
  CHECK(cli_build_memory_read(0x6108, 0x0000, 0x10, cdb, &e) == -1);
}

static void test_peek_length_bounds_and_segment_wrap_are_refused(void) {
  unsigned char cdb[10];
  ft_err e;
  CHECK(cli_build_memory_read(0x4000, 0x7640, 0, cdb, &e) == -1);
  CHECK(cli_build_memory_read(0x4000, 0x0000, MAINT_MAX_PEEK_BYTES + 1, cdb,
                              &e) == -1);
  CHECK(cli_build_memory_read(0x4000, 0xfe00, 0x201, cdb, &e) == -1);
}

static void test_live_write_wire_bytes_for_8eee_and_7557(void) {
  static const unsigned char want_live_cdb[10] = {0x3b, 0x01, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x0e, 0x00};
  static const unsigned char want_live_buf[14] = {0x01, 0x40, 0x00, 0x8e, 0xee,
                                                  0x00, 0x00, 0x00, 0x00, 0x00,
                                                  0x11, 0x22, 0x33, 0x44};
  static const unsigned char want_seek_cdb[10] = {0x3b, 0x01, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x00, 0x0c, 0x00};
  static const unsigned char want_seek_buf[12] = {
    0x01, 0x40, 0x00, 0x75, 0x57, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01};
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_live_write(0x8eee, marker, 4, cdb, buf, sizeof buf, &e) ==
        14);
  CHECK(memcmp(cdb, want_live_cdb, 10) == 0);
  CHECK(memcmp(buf, want_live_buf, 14) == 0);
  CHECK(cli_build_live_write(0x7557, seek_enable, 2, cdb, buf, sizeof buf,
                             &e) == 12);
  CHECK(memcmp(cdb, want_seek_cdb, 10) == 0);
  CHECK(memcmp(buf, want_seek_buf, 12) == 0);
}

static void test_live_7557_by_one_and_the_three_targets_are_allowed(void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_live_write(0x7557, seek_enable, 1, cdb, buf, sizeof buf,
                             &e) == 11);
  CHECK(cli_build_live_write(0x8ed4, marker, 4, cdb, buf, sizeof buf, &e) ==
        14);
  CHECK(cli_build_live_write(0x8edc, marker, 4, cdb, buf, sizeof buf, &e) ==
        14);
  CHECK(cli_build_live_write(0x8ee4, marker, 4, cdb, buf, sizeof buf, &e) ==
        14);
}

static void test_live_neighbours_lengths_positions_and_table_are_refused(void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_live_write(0x8eed, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8eef, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8eee, marker, 3, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8eee, marker, 5, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8eee, marker, 0, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x7557, marker, 3, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x7557, marker, 0, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x7558, marker, 1, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8ed0, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8ed8, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8ee0, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8ed4, marker, 2, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x7640, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x18eee, marker, 4, cdb, buf, sizeof buf, &e) ==
        -1);
  CHECK(cli_build_live_write(0x8eee, marker, 4, cdb, buf, 13, &e) == -1);
  CHECK(strlen(e.message) > 0);
}

static void test_timing_table_writer_is_not_widened_to_live_addresses(void) {
  unsigned char cdb[10], buf[PACKET_CAPACITY];
  ft_err e;
  CHECK(cli_build_memory_write(0x4000, 0x8eee, marker, 4, cdb, buf, sizeof buf,
                               &e) == -1);
  CHECK(cli_build_memory_write(0x4000, 0x7557, marker, 1, cdb, buf, sizeof buf,
                               &e) == -1);
}

int main(void) {
  test_port_write_to_0x344_wire_bytes();
  test_ports_other_than_0x342_and_0x344_are_refused();
  test_timing_table_write_wire_bytes();
  test_timing_table_runs_from_7640_to_76bb();
  test_memory_write_outside_segment_size_or_buffer_is_refused();
  test_every_packet_is_longer_than_the_header_the_scanner_subtracts_unchecked();
  test_peek_wire_bytes();
  test_faul_pixs_peek_is_flexcolor_s_own_read();
  test_flash_top_peek_wire_bytes();
  test_loader_rom_peek_ends_at_c000_7fff();
  test_chip_select_0_and_1_windows_and_other_segments_refused();
  test_peek_length_bounds_and_segment_wrap_are_refused();
  test_live_write_wire_bytes_for_8eee_and_7557();
  test_live_7557_by_one_and_the_three_targets_are_allowed();
  test_live_neighbours_lengths_positions_and_table_are_refused();
  test_timing_table_writer_is_not_widened_to_live_addresses();
  return TEST_DONE();
}
