/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ftest.h"
#include "sgio.h"

#define LINUX_SG_DXFER_NONE (-1)
#define LINUX_SG_DXFER_TO_DEV (-2)
#define LINUX_SG_DXFER_FROM_DEV (-3)

#define LINUX_DID_NO_CONNECT 0x01
#define LINUX_DID_BUS_BUSY 0x02
#define LINUX_DID_TIME_OUT 0x03

#define LINUX_DRIVER_ERROR 0x04
#define LINUX_DRIVER_TIMEOUT 0x06
#define LINUX_DRIVER_SENSE 0x08

#define SCSI_STATUS_CHECK_CONDITION 0x02
#define SCSI_STATUS_BUSY 0x08

#define SRB_FROM_DEVICE 0x40
#define SRB_TO_DEVICE 0x80
#define SRB_NO_DATA 0x00

#define LINE_BYTES 3996
#define SET_WINDOW_DESCRIPTOR_BYTES 84
#define MICROCODE_PACKET_HEADER_BYTES 10
#define MICROCODE_CHUNK_CODE_BYTES 4096

static void test_direction_follows_the_srb_byte(void) {
  CHECK(io_sgio_dir(SRB_FROM_DEVICE, 2) == LINUX_SG_DXFER_FROM_DEV);
  CHECK(io_sgio_dir(SRB_TO_DEVICE, 84) == LINUX_SG_DXFER_TO_DEV);
  CHECK(io_sgio_dir(SRB_NO_DATA, 0) == LINUX_SG_DXFER_NONE);
}

static void test_no_payload_is_always_no_data_phase(void) {
  CHECK(io_sgio_dir(SRB_FROM_DEVICE, 0) == LINUX_SG_DXFER_NONE);
  CHECK(io_sgio_dir(SRB_TO_DEVICE, 0) == LINUX_SG_DXFER_NONE);
}

static void test_full_read_moves_every_byte(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, 0, 0, 0, LINE_BYTES, &moved) == 0 &&
        moved == LINE_BYTES);
}

static void test_empty_read_underrun_is_not_an_error(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, 0, 0, LINE_BYTES, LINE_BYTES, &moved) == 0 &&
        moved == 0);
}

static void test_partial_read_underrun_is_not_an_error(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, 0, 0, 1000, LINE_BYTES, &moved) == 0 &&
        moved == 2996);
}

static void test_resid_past_length_or_negative_cannot_make_bytes_up(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, 0, 0, 5000, LINE_BYTES, &moved) == 0 && moved == 0);
  CHECK(io_sgio_result(0, 0, 0, -4, LINE_BYTES, &moved) == 0 &&
        moved == LINE_BYTES);
}

static void test_no_data_phase_completes_with_zero_bytes(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, 0, 0, 0, 0, &moved) == 0 && moved == 0);
}

static void test_driver_sense_with_good_status_is_a_completion(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, 0, LINUX_DRIVER_SENSE, 0, 84, &moved) == 0 &&
        moved == 84);
}

static void test_did_time_out_and_driver_timeout_are_timeouts(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, LINUX_DID_TIME_OUT, 0, 0, 2, &moved) ==
          IO_SGIO_TIMEOUT &&
        moved == 0);
  CHECK(io_sgio_result(0, 0, LINUX_DRIVER_TIMEOUT, 0, 2, &moved) ==
        IO_SGIO_TIMEOUT);
}

static void
test_did_no_connect_for_3_s_after_the_microcode_trailer_is_a_named_error(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(0, LINUX_DID_NO_CONNECT, 0, 0, 2, &moved) ==
          IO_SGIO_ERROR &&
        moved == 0);
  CHECK(strcmp(io_sgio_host_name(LINUX_DID_NO_CONNECT), "DID_NO_CONNECT") == 0);
}

static void test_check_condition_with_sense_is_an_error(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(SCSI_STATUS_CHECK_CONDITION, 0, LINUX_DRIVER_SENSE, 0, 2,
                       &moved) == IO_SGIO_ERROR);
}

static void test_busy_bus_busy_and_driver_error_are_errors(void) {
  unsigned moved = 99;
  CHECK(io_sgio_result(SCSI_STATUS_BUSY, 0, 0, 0, 2, &moved) == IO_SGIO_ERROR);
  CHECK(io_sgio_result(0, LINUX_DID_BUS_BUSY, 0, 0, 2, &moved) ==
        IO_SGIO_ERROR);
  CHECK(io_sgio_result(0, 0, LINUX_DRIVER_ERROR, 0, 2, &moved) ==
        IO_SGIO_ERROR);
}

static void test_unknown_host_status_has_an_empty_name(void) {
  CHECK(strcmp(io_sgio_host_name(0x42), "") == 0);
}

static void test_flexcolor_set_window_asks_for_21504_bytes_not_84(void) {
  static const unsigned char flexcolor_set_window_cdb[10] = {
    0x24, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
  CHECK(io_sgio_out_len(flexcolor_set_window_cdb, 10,
                        SET_WINDOW_DESCRIPTOR_BYTES) == 21504);
}

static void test_microcode_chunk_and_trailer_ask_for_their_own_length(void) {
  static const unsigned char microcode_chunk_cdb[10] = {
    0x3b, 0x01, 0, 0, 0, 0, 0, 0x10, 0x0a, 0};
  static const unsigned char microcode_trailer_cdb[10] = {
    0x3b, 0x01, 0, 0, 0, 0, 0, 0x00, 0x0a, 0};
  CHECK(io_sgio_out_len(
          microcode_chunk_cdb, 10,
          MICROCODE_PACKET_HEADER_BYTES + MICROCODE_CHUNK_CODE_BYTES) ==
        MICROCODE_PACKET_HEADER_BYTES + MICROCODE_CHUNK_CODE_BYTES);
  CHECK(
    io_sgio_out_len(microcode_trailer_cdb, 10, MICROCODE_PACKET_HEADER_BYTES) ==
    MICROCODE_PACKET_HEADER_BYTES);
}

static void test_six_byte_scanner_ready_cdb_keeps_the_host_length(void) {
  static const unsigned char scanner_ready_cdb[6] = {0xdf, 0, 0, 0, 0x02, 0};
  CHECK(io_sgio_out_len(scanner_ready_cdb, 6, 2) == 2);
}

int main(void) {
  test_direction_follows_the_srb_byte();
  test_no_payload_is_always_no_data_phase();
  test_full_read_moves_every_byte();
  test_empty_read_underrun_is_not_an_error();
  test_partial_read_underrun_is_not_an_error();
  test_resid_past_length_or_negative_cannot_make_bytes_up();
  test_no_data_phase_completes_with_zero_bytes();
  test_driver_sense_with_good_status_is_a_completion();
  test_did_time_out_and_driver_timeout_are_timeouts();
  test_did_no_connect_for_3_s_after_the_microcode_trailer_is_a_named_error();
  test_check_condition_with_sense_is_an_error();
  test_busy_bus_busy_and_driver_error_are_errors();
  test_unknown_host_status_has_an_empty_name();
  test_flexcolor_set_window_asks_for_21504_bytes_not_84();
  test_microcode_chunk_and_trailer_ask_for_their_own_length();
  test_six_byte_scanner_ready_cdb_keeps_the_host_length();
  return TEST_DONE();
}
