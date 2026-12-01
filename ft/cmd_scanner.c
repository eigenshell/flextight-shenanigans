/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_endian.h"
#include "ft_upload.h"
#include "io_scsi.h"
#include "sc_commands.h"
#include "sc_motion.h"
#include "sc_run.h"

static const uint8_t CDB_READ10_IMAGE[10] = {0x28, 0, 0, 0, 0x28,
                                             0,    0, 0, 0, 0};
static const uint8_t CDB_GET_WINDOW[10] = {
  0x25, 0, 0, 0, 0, 0, 0, SC_SET_WINDOW_DESCRIPTOR_BYTES, 0, 0};
static const uint8_t CDB_FLEXCOLOR_KHWISCANSTOP_NEVER_TRACED[6] = {0xdb, 0, 0,
                                                                   0,    0, 0};

static void print_live_fields_of_inquiry_handler_3000_2199(
  const uint8_t* inquiry) {
  printf("  live   : sensors(0x310) %02x  ring write 8614 %" PRIu32
         " read 8610 %" PRIu32 " state 8ecd %u  phase 8f36 %u\n",
         inquiry[0x24], ft_read_little_endian32(inquiry + 0x25),
         ft_read_little_endian32(inquiry + 0x29), inquiry[0x35], inquiry[0x36]);
}

int cli_cmd_inquiry(void) {
  uint8_t buf[SC_INQUIRY_LENGTH];
  int r, i;
  r = sc_send_inquiry(buf);
  if(r < 0) {
    printf("INQUIRY: %s\n", io_describe_last_failure(r));
    return 1;
  }
  printf("INQUIRY: %d bytes\n", r);
  printf("  vendor : %.8s\n", buf + 8);
  printf("  product: %.16s\n", buf + 16);
  printf("  version: %.4s\n", buf + 32);
  printf("  raw    :");
  for(i = 0; i < r; i++)
    printf("%s %02x", i && i % 16 == 0 ? "\n          " : "", buf[i]);
  printf("\n");
  if(r > 0x36 && !ft_is_loader(buf, (size_t)r))
    print_live_fields_of_inquiry_handler_3000_2199(buf);
  if(ft_is_loader(buf, (size_t)r))
    printf(
      "  NOTE: loader firmware (after a power-up) — any other "
      "command uploads MICROCOD.3XX first.\n");
  return 0;
}

int cli_cmd_poll(int n, int quiet) {
  int i;
  for(i = 0; i < n; i++) {
    int v = sc_poll_scanner_ready();
    if(v < 0) {
      printf("poll %d: %s\n", i, io_describe_last_failure(v));
      return 1;
    }
    if(!quiet)
      printf("poll %d: %04x  %s\n", i, v,
             sc_name_scanner_ready_status((unsigned)v));
    else if(i == 0 || i == n - 1)
      printf("poll %d: %04x  %s\n", i, v,
             sc_name_scanner_ready_status((unsigned)v));
  }
  return 0;
}

static int win_exchange(uint8_t descriptor_then_status[84],
                        int print_both_sides) {
  uint8_t send[84];
  int r, i;
  memcpy(send, descriptor_then_status, 84);
  r = sc_exchange_set_window(descriptor_then_status);
  if(print_both_sides) {
    printf("  sent:");
    for(i = 0; i < 84; i++) printf(" %02x", send[i]);
    printf("\n  recv:");
    for(i = 0; i < 84; i++) printf(" %02x", descriptor_then_status[i]);
    printf("\n");
  }
  return r;
}

int cli_send_win(const uint8_t* tmpl, const char* label) {
  int r = sc_send_window(tmpl);
  if(r < 0) printf("SetWindow (%s): %s\n", label, io_describe_last_failure(r));
  return r < 0 ? 1 : 0;
}

int cli_cmd_win(void) {
  uint8_t desc[84];
  int r;
  sc_copy_idle_window(desc);
  r = win_exchange(desc, 1);
  if(r < 0) {
    printf("SetWindow: %s\n", io_describe_last_failure(r));
    return 1;
  }
  printf(
    "SetWindow: %d bytes; device state bytes 0-7 = %02x %02x %02x %02x "
    "%02x %02x %02x %02x\n",
    r, desc[0], desc[1], desc[2], desc[3], desc[4], desc[5], desc[6], desc[7]);
  return 0;
}

int cli_cmd_stop_as_flexcolor_ends_a_preview_twice_without_parking(void) {
  uint8_t scan_unused[84], end[84];
  sc_copy_scan_template(SC_TEMPLATE_PREVIEW, scan_unused, end);
  printf("end of scan (END_WIN x2)\n");
  return cli_send_win(end, "end") || cli_send_win(end, "end");
}

static int send_untraced_scanstop_without_data(void) {
  int r = io_send_command(CDB_FLEXCOLOR_KHWISCANSTOP_NEVER_TRACED, 6, 0x00,
                          NULL, 0, SC_COMMAND_TIMEOUT_MS);
  printf("ScanStop (no data): %s\n",
         r >= 0 ? "ok" : io_describe_last_failure(r));
  return r;
}

static int send_untraced_scanstop_reading_two_bytes(void) {
  uint8_t two_bytes[2] = {0, 0};
  int r =
    io_send_command(CDB_FLEXCOLOR_KHWISCANSTOP_NEVER_TRACED, 6, IO_FROM_DEVICE,
                    two_bytes, sizeof two_bytes, SC_COMMAND_TIMEOUT_MS);
  printf("ScanStop (2-byte in): %s\n",
         r >= 0 ? "ok" : io_describe_last_failure(r));
  return r;
}

int cli_cmd_scanstop(void) {
  int r = send_untraced_scanstop_without_data();
  if(r < 0) r = send_untraced_scanstop_reading_two_bytes();
  return r < 0;
}

int cli_cmd_goto(long pos) {
  return sc_move_to(pos, "absolute", &g_cli_messages) != 0;
}

int cli_cmd_move(long delta, int steps) {
  return sc_move_by(delta, steps, &g_ctrl_c_pressed, &g_cli_messages) != 0;
}

int cli_read_pages(int print_first_bytes) {
  size_t i;
  for(i = 0; i < SC_FLEXCOLOR_PAGE_BURST_COUNT; i++) {
    const sc_read_buffer_page* page = &sc_flexcolor_page_burst[i];
    uint8_t buf[1024];
    int r, j;
    r = sc_read_page(page, buf);
    if(r < 0) {
      printf("%s: %s\n", page->name, io_describe_last_failure(r));
      continue;
    }
    if(!print_first_bytes) continue;
    printf("%s (%02x/%06lx, %u bytes):", page->name, page->segment_high_byte,
           (unsigned long)page->offset, page->length);
    for(j = 0; j < r && j < 48; j++) printf(" %02x", buf[j]);
    printf("%s\n", r > 48 ? " ..." : "");
  }
  return 0;
}

static void put_block_length_in_bytes_7_8(uint8_t cdb[10],
                                          uint16_t block_length) {
  cdb[7] = (uint8_t)(block_length >> 8);
  cdb[8] = (uint8_t)(block_length & 0xff);
}

int cli_cmd_grab(long blocks, uint16_t blklen, const char* out) {
  uint8_t* buf;
  FILE* f;
  long b;
  int bad = 0;

  if(blklen == 0) blklen = 3996;
  if(blklen > 65000) {
    fprintf(stderr, "block len too big\n");
    return 1;
  }
  buf = malloc(blklen);
  if(!buf) return 1;

  f = fopen(out, "wb");
  if(!f) {
    perror(out);
    free(buf);
    return 1;
  }

  uint8_t cdb[10];
  memcpy(cdb, CDB_READ10_IMAGE, sizeof cdb);
  put_block_length_in_bytes_7_8(cdb, blklen);
  for(b = 0; b < blocks; b++) {
    int r = io_send_command(cdb, 10, IO_FROM_DEVICE, buf, blklen,
                            SC_COMMAND_TIMEOUT_MS);
    if(r < 0) {
      printf("grab %ld: %s, stopping\n", b, io_describe_last_failure(r));
      bad = 1;
      break;
    }
    if(fwrite(buf, 1, (size_t)r, f) != (size_t)r) {
      bad = 1;
      break;
    }
    if(blocks > 20 && (b % 100) == 0)
      printf("grab %ld/%ld\r", b, blocks), fflush(stdout);
  }
  fclose(f);
  free(buf);
  printf("\nwrote %ld blocks x %u bytes -> %s%s\n", blocks, blklen, out,
         bad ? " (INCOMPLETE)" : "");
  return bad;
}

int cli_cmd_getwin(void) {
  uint8_t buf[SC_SET_WINDOW_DESCRIPTOR_BYTES];
  int r, i;
  memset(buf, 0, SC_SET_WINDOW_DESCRIPTOR_BYTES);
  r = io_send_command(CDB_GET_WINDOW, 10, IO_FROM_DEVICE, buf,
                      SC_SET_WINDOW_DESCRIPTOR_BYTES, SC_COMMAND_TIMEOUT_MS);
  if(r < 0) {
    printf("getwin: %s\n", io_describe_last_failure(r));
    return 1;
  }
  printf("getwin: %d bytes", r);
  for(i = 0; i < r && i < 0x54; i++)
    printf("%s %02x", i % 16 == 0 ? "\n  " : "", buf[i]);
  printf("\n  @56 ccd %" PRIu32 " @60 lens %" PRIu32 "\n",
         ft_read_big_endian32(buf, FT_SET_WINDOW_CCD_BE32_OFFSET),
         ft_read_big_endian32(buf, FT_SET_WINDOW_LENS_BE32_OFFSET));
  return 0;
}
