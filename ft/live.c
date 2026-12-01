/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "io_scsi.h"
#include "maint.h"

/* How long to stay off the bus after a write, in milliseconds. The
 * scanner runs a write (0x3b) later, in its main loop. If another command
 * (even a status poll or a read) arrives before that, the write is lost.
 * The handoff says "a few ms"; ft maint waits 3000 ms when idle. */
#define DEFAULT_SETTLE_MS 10

#define SCAN_STATE_IDLE 8
#define SCAN_STATE_SCANNING 36
#define SCAN_STATE_UNKNOWN (-1)

#define INQUIRY_LENGTH 96
#define INQUIRY_SCAN_STATE_OFFSET 0x35
#define COMMAND_TIMEOUT_MS 3000
#define LIVE_PACKET_SPARE_BYTES 16

typedef enum {
  POKE_OK,
  POKE_REFUSED_NOTHING_SENT,
  POKE_SEND_FAILED,
  POKE_READ_BACK_FAILED,
  POKE_MISMATCH
} poke_result;

static int32_t read_scan_state(void) {
  static const uint8_t inquiry_command[6] = {0x12, 0, 0, 0, INQUIRY_LENGTH, 0};
  uint8_t inquiry_response[INQUIRY_LENGTH];
  memset(inquiry_response, 0, sizeof inquiry_response);

  int response = io_send_command(inquiry_command, sizeof inquiry_command,
                                 IO_FROM_DEVICE, inquiry_response,
                                 sizeof inquiry_response, COMMAND_TIMEOUT_MS);
  bool answer_reaches_the_scan_state = response > INQUIRY_SCAN_STATE_OFFSET;
  if(answer_reaches_the_scan_state == false) {
    return SCAN_STATE_UNKNOWN;
  }
  return inquiry_response[INQUIRY_SCAN_STATE_OFFSET];
}

static poke_result poke_and_verify(uint32_t offset_in_data_segment,
                                   const uint8_t* data_in_memory_order,
                                   uint32_t length_bytes, uint8_t* read_back,
                                   int32_t* failed_io_result_or_zero,
                                   ft_err* refusal, uint32_t settle_ms) {
  uint8_t write_command[10];
  uint8_t write_packet[MAINT_HEADER_BYTES + LIVE_PACKET_SPARE_BYTES];
  *failed_io_result_or_zero = 0;

  int32_t packet_length = cli_build_live_write(
    offset_in_data_segment, data_in_memory_order, length_bytes, write_command,
    write_packet, sizeof write_packet, refusal);
  if(packet_length < 0) {
    return POKE_REFUSED_NOTHING_SENT;
  }

  uint32_t accepted_packet_length = (uint32_t)packet_length;
  int response =
    io_send_command(write_command, sizeof write_command, IO_TO_DEVICE,
                    write_packet, accepted_packet_length, COMMAND_TIMEOUT_MS);
  if(response < 0) {
    *failed_io_result_or_zero = response;
    return POKE_SEND_FAILED;
  }

  /* Stay off the bus so the scanner's main loop runs the write before
   * the next command (our read) replaces it. */
  io_sleep_ms(settle_ms);

  uint8_t peek_command[10];
  if(cli_build_memory_read(MAINT_SEGMENT_DATA, offset_in_data_segment,
                           length_bytes, peek_command, refusal) < 0) {
    return POKE_REFUSED_NOTHING_SENT;
  }
  memset(read_back, 0, length_bytes);
  response = io_send_command(peek_command, sizeof peek_command, IO_FROM_DEVICE,
                             read_back, length_bytes, COMMAND_TIMEOUT_MS);
  if(response < 0) {
    *failed_io_result_or_zero = response;
    return POKE_READ_BACK_FAILED;
  }

  if(memcmp(read_back, data_in_memory_order, length_bytes) != 0) {
    return POKE_MISMATCH;
  }
  return POKE_OK;
}

int cli_cmd_live(int argc, char** argv) {
  if(argc < 3 || argc > 4 || strcmp(argv[0], "poke") != 0) {
    fprintf(stderr, "live poke <hexoff> <hexbytes> [settle_ms]\n");
    return 2;
  }

  char* end_of_number;
  unsigned long offset = strtoul(argv[1], &end_of_number, 16);
  if(argv[1][0] == '\0' || *end_of_number != '\0') {
    fprintf(stderr, "live: offset must be hex, e.g. 8eee\n");
    return 2;
  }

  uint8_t data[4];
  uint32_t length = 0;
  const char* hex_digits = argv[2];
  while(
    hex_digits[0] != '\0' && hex_digits[1] != '\0' && length < sizeof data) {
    unsigned value;
    if(sscanf(hex_digits, "%2x", &value) != 1) {
      break;
    }
    data[length] = (uint8_t)value;
    length++;
    hex_digits += 2;
  }
  if(*hex_digits != '\0' || length == 0) {
    fprintf(stderr, "live: bad hex bytes (1..4 bytes, e.g. 11223344)\n");
    return 2;
  }

  uint32_t settle_ms = DEFAULT_SETTLE_MS;
  if(argc == 4) {
    settle_ms = (uint32_t)strtoul(argv[3], NULL, 10);
  }

  int32_t scan_state = read_scan_state();
  if(scan_state != SCAN_STATE_SCANNING && scan_state != SCAN_STATE_IDLE) {
    fprintf(stderr,
            "live: scan state %d, not 36 (scanning) or 8 (idle); "
            "refusing\n",
            (int)scan_state);
    return 1;
  }
  printf("scan state %d\n", (int)scan_state);

  uint8_t read_back[4];
  int32_t scsi_code = 0;
  ft_err error;
  poke_result result = poke_and_verify(
    (uint32_t)offset, data, length, read_back, &scsi_code, &error, settle_ms);

  printf("wrote 4000:%04lx:", offset);
  for(uint32_t i = 0; i < length; i++) {
    printf(" %02x", data[i]);
  }
  printf("  (settle %u ms)\n", (unsigned)settle_ms);

  int exit_code = 1;
  switch(result) {
    case POKE_OK:
      printf("read back: same bytes: PASS\n");
      exit_code = 0;
      break;
    case POKE_REFUSED_NOTHING_SENT:
      fprintf(stderr, "%s\n", error.message);
      exit_code = 2;
      break;
    case POKE_SEND_FAILED:
      printf("write: %s\n", io_describe_last_failure(scsi_code));
      break;
    case POKE_READ_BACK_FAILED:
      printf("read back: %s\n", io_describe_last_failure(scsi_code));
      break;
    case POKE_MISMATCH:
      printf("read back:");
      for(uint32_t i = 0; i < length; i++) {
        printf(" %02x", read_back[i]);
      }
      printf("  MISMATCH: write lost or not run yet\n");
      break;
  }
  return exit_code;
}
