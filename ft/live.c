/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft live poke: change the scanner's memory while a scan is running
 * (notes/handoff-live-mode-focus-test.md). For now only the first step,
 * test H10: write a few bytes and read them back. */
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

/* INQUIRY byte 0x35 is the microcode's scan state (verified, test H1). */
#define STATE_IDLE 8
#define STATE_SCANNING 36
/* read_scan_state's answer when the scanner did not tell us */
#define STATE_UNKNOWN (-1)

/* INQUIRY: "who are you?", asking for 96 bytes */
#define INQUIRY_LENGTH 96
/* where the microcode puts its scan state in the INQUIRY answer */
#define INQUIRY_SCAN_STATE_OFFSET 0x35
#define COMMAND_TIMEOUT_MS 3000
/* the live addresses are all in the scanner's data segment */
#define LIVE_SEGMENT 0x4000

/* How a poke-and-verify went. */
typedef enum {
  /* written, and the same bytes read back */
  POKE_OK,
  /* not on the live whitelist (cli_build_live_write): nothing was sent */
  POKE_REFUSED,
  /* the write command itself failed on the bus */
  POKE_SEND_FAILED,
  /* the write went out, but reading it back failed */
  POKE_PEEK_FAILED,
  /* the read-back bytes differ: the write was lost or not run (yet) */
  POKE_MISMATCH
} poke_result;

/* Asks the scanner (INQUIRY) for its scan state, byte 0x35: STATE_IDLE,
 * STATE_SCANNING, or another state number. STATE_UNKNOWN when INQUIRY
 * failed or its answer was too short to hold byte 0x35. */
static int32_t read_scan_state(void) {
  static const uint8_t inquiry_command[6] = {0x12, 0, 0, 0, INQUIRY_LENGTH, 0};
  uint8_t inquiry_response[INQUIRY_LENGTH];
  memset(inquiry_response, 0, sizeof inquiry_response);

  int response = io_send_command(inquiry_command, sizeof inquiry_command,
                                 IO_FROM_DEVICE, inquiry_response,
                                 sizeof inquiry_response, COMMAND_TIMEOUT_MS);
  /* A negative response is an error code. A short answer (the loader's,
   * for instance) does not reach byte 0x35 at all. */
  if(response <= INQUIRY_SCAN_STATE_OFFSET) {
    return STATE_UNKNOWN;
  }
  return inquiry_response[INQUIRY_SCAN_STATE_OFFSET];
}

/* Writes length bytes to scanner memory 4000:offset, waits settle_ms,
 * then reads the same bytes back and compares them.
 *
 * offset      address inside segment 4000; offset/length must be on the
 *             cli_build_live_write whitelist
 * data        the bytes to write, in memory order (little-endian values)
 * length      how many bytes (1..4)
 * read_back   receives the bytes read back (length bytes); filled on
 *             POKE_OK and POKE_MISMATCH
 * scsi_code   receives the failing io_result (io_error_text) on
 *             POKE_SEND_FAILED / POKE_PEEK_FAILED, else 0
 * error       receives the reason on POKE_REFUSED
 * settle_ms   bus silence between write and read back
 *
 * Sends nothing at all when the write is refused. Does not check the scan
 * state: the caller decides when a write is safe. */
static poke_result poke_and_verify(uint32_t offset, const uint8_t* data,
                                   uint32_t length, uint8_t* read_back,
                                   int32_t* scsi_code, ft_err* error,
                                   uint32_t settle_ms) {
  uint8_t write_command[10];
  /* header + at most 4 data bytes; leave room to spare */
  uint8_t write_packet[MAINT_HEADER_BYTES + 16];
  *scsi_code = 0;

  /* Build the write first: refused means nothing goes on the wire. */
  int32_t packet_length =
    cli_build_live_write(offset, data, length, write_command, write_packet,
                         sizeof write_packet, error);
  if(packet_length < 0) {
    return POKE_REFUSED;
  }

  /* safe: packet_length is positive inside this branch */
  int response =
    io_send_command(write_command, sizeof write_command, IO_TO_DEVICE,
                    write_packet, (uint32_t)packet_length, COMMAND_TIMEOUT_MS);
  if(response < 0) {
    *scsi_code = response;
    return POKE_SEND_FAILED;
  }

  /* Stay off the bus so the scanner's main loop runs the write before
   * the next command (our read) replaces it. */
  io_sleep_ms(settle_ms);

  /* Read the same bytes back (READ BUFFER 0x3c = memory read). The
   * whitelist above already limits offset/length, so this cannot fail. */
  uint8_t peek_command[10];
  if(cli_build_memory_read(LIVE_SEGMENT, offset, length, peek_command, error) <
     0) {
    return POKE_REFUSED;
  }
  memset(read_back, 0, length);
  response = io_send_command(peek_command, sizeof peek_command, IO_FROM_DEVICE,
                             read_back, length, COMMAND_TIMEOUT_MS);
  if(response < 0) {
    *scsi_code = response;
    return POKE_PEEK_FAILED;
  }

  /* A short read counts as a mismatch: the missing bytes stay 0. */
  if(memcmp(read_back, data, length) != 0) {
    return POKE_MISMATCH;
  }
  return POKE_OK;
}

/* live poke <hexoff> <hexbytes> [settle_ms]
 * Test H10 (notes/handoff-live-mode-focus-test.md): write a few bytes to
 * scanner memory 4000:<hexoff> while a scan runs, then read them back.
 * Only the live whitelist is allowed (cli_build_live_write). Unlike
 * maint, this does not need an idle scanner, but it refuses unless the
 * scan state (INQUIRY byte 0x35) is 36 (scanning) or 8 (idle). The bytes
 * are given in memory order: "11223344" writes 11 at <hexoff>. */
int cli_cmd_live(int argc, char** argv) {
  if(argc < 3 || argc > 4 || strcmp(argv[0], "poke") != 0) {
    fprintf(stderr, "live poke <hexoff> <hexbytes> [settle_ms]\n");
    return 2;
  }

  /* the address: hex, inside segment 4000 */
  char* end_of_number;
  unsigned long offset = strtoul(argv[1], &end_of_number, 16);
  if(argv[1][0] == '\0' || *end_of_number != '\0') {
    fprintf(stderr, "live: offset must be hex, e.g. 8eee\n");
    return 2;
  }

  /* the bytes: two hex digits each, at most 4 */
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

  /* optional: how long to stay off the bus after the write */
  uint32_t settle_ms = DEFAULT_SETTLE_MS;
  if(argc == 4) {
    settle_ms = (uint32_t)strtoul(argv[3], NULL, 10);
  }

  /* Ask for the scan state now (the INQUIRY from opening is stale). */
  int32_t scan_state = read_scan_state();
  if(scan_state != STATE_SCANNING && scan_state != STATE_IDLE) {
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
    case POKE_REFUSED:
      fprintf(stderr, "%s\n", error.message);
      exit_code = 2;
      break;
    case POKE_SEND_FAILED:
      printf("write: %s\n", io_error_text(scsi_code));
      break;
    case POKE_PEEK_FAILED:
      printf("read back: %s\n", io_error_text(scsi_code));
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
