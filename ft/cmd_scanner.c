/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scanner's single commands (inquiry, poll, win, stop, scanstop,
 * goto, move, pages, grab, getwin): most a thin wrapper around Sancho;
 * scanstop, grab and getwin, which only ft sends, carry their own CDBs.
 * The microcode upload lives in microcode.c, live poke in live.c. */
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

/* READ(10) of image data; the block length goes in bytes 7-8 */
static const uint8_t CDB_GRAB[10] = {0x28, 0, 0, 0, 0x28, 0, 0, 0, 0, 0};
/* GET WINDOW, the length (0x54 = SC_WINDOW_LENGTH) in bytes 6-7 as SET
 * WINDOW */
static const uint8_t CDB_GET_WINDOW[10] = {0x25, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
/* kHwiScanStop */
static const uint8_t CDB_SCANSTOP[6] = {0xdb, 0, 0, 0, 0, 0};

int cli_cmd_inquiry(void) {
  uint8_t buf[SC_INQUIRY_LENGTH];
  int r, i;
  r = sc_inquiry(buf);
  if(r < 0) {
    printf("INQUIRY: %s\n", io_error_text(r));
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
  /* microcode live fields (firmware walkthrough §4, handler 3000:2199) */
  if(r > 0x36 && !ft_is_loader(buf, (size_t)r))
    printf("  live   : sensors(0x310) %02x  ring write 8614 %" PRIu32
           " read 8610 %" PRIu32 " state 8ecd %u  phase 8f36 %u\n",
           buf[0x24], ft_read_little_endian32(buf + 0x25),
           ft_read_little_endian32(buf + 0x29), buf[0x35], buf[0x36]);
  /* Loader identity means the microcode upload dance is required first. */
  if(ft_is_loader(buf, (size_t)r))
    printf(
      "  NOTE: loader firmware (after a power-up) — any other "
      "command uploads MICROCOD.3XX first.\n");
  return 0;
}

int cli_cmd_poll(int n, int quiet) {
  int i;
  for(i = 0; i < n; i++) {
    int v = sc_poll_once();
    if(v < 0) {
      printf("poll %d: %s\n", i, io_error_text(v));
      return 1;
    }
    if(!quiet)
      printf("poll %d: %04x  %s\n", i, v, sc_poll_name((unsigned)v));
    else if(i == 0 || i == n - 1)
      printf("poll %d: %04x  %s\n", i, v, sc_poll_name((unsigned)v));
  }
  return 0;
}

/* One SetWindow exchange: send descriptor, device overlays status into the
 * same buffer. Returns transport code (>=0 = bytes) and prints both sides
 * when trace is set. */
static int win_exchange(uint8_t desc[84], int trace) {
  uint8_t send[84];
  int r, i;
  memcpy(send, desc, 84);
  r = sc_window_exchange(desc);
  if(trace) {
    printf("  sent:");
    for(i = 0; i < 84; i++) printf(" %02x", send[i]);
    printf("\n  recv:");
    for(i = 0; i < 84; i++) printf(" %02x", desc[i]);
    printf("\n");
  }
  return r;
}

/* Send one template verbatim (copied: the device overlays status). */
int cli_send_win(const uint8_t* tmpl, const char* label) {
  int r = sc_send_window(tmpl);
  if(r < 0) printf("SetWindow (%s): %s\n", label, io_error_text(r));
  return r < 0 ? 1 : 0;
}

int cli_cmd_win(void) {
  uint8_t desc[84];
  int r;
  sc_copy_idle_window(desc);
  r = win_exchange(desc, 1);
  if(r < 0) {
    printf("SetWindow: %s\n", io_error_text(r));
    return 1;
  }
  printf(
    "SetWindow: %d bytes; device state bytes 0-7 = %02x %02x %02x %02x "
    "%02x %02x %02x %02x\n",
    r, desc[0], desc[1], desc[2], desc[3], desc[4], desc[5], desc[6], desc[7]);
  return 0;
}

/* End-of-scan descriptor x2: what FlexColor sends both after the last
 * ReadExt of a full preview and when the user stops a preview halfway
 * (session 5, pid 412 seq 64719 / 80710). FlexColor does not park after. */
int cli_cmd_stop(void) {
  uint8_t scan_unused[84], end[84];
  sc_copy_scan_template(SC_TEMPLATE_PREVIEW, scan_unused, end);
  printf("end of scan (END_WIN x2)\n");
  return cli_send_win(end, "end") || cli_send_win(end, "end");
}

/* 0xdb ScanStop: in FlexColor's opcode table (kHwiScanStop) but never seen
 * on the wire; 6-byte by the CDB length rule, no data phase. */
int cli_cmd_scanstop(void) {
  /* scsiscan rejects a NULL carrier (GLE 87): try no-data flags with a
   * dummy buffer first, then a 2-byte data-in. */
  uint8_t dummy[2] = {0, 0};
  int r =
    io_send_command(CDB_SCANSTOP, 6, 0x00, dummy, 0, SC_COMMAND_TIMEOUT_MS);
  printf("ScanStop (no data): %s\n", r >= 0 ? "ok" : io_error_text(r));
  if(r < 0) {
    r = io_send_command(CDB_SCANSTOP, 6, IO_FROM_DEVICE, dummy, 2,
                        SC_COMMAND_TIMEOUT_MS);
    printf("ScanStop (2-byte in): %s\n", r >= 0 ? "ok" : io_error_text(r));
  }
  return r < 0;
}

int cli_cmd_goto(long pos) {
  return sc_move_to(pos, "absolute", cli_print_message) != 0;
}

int cli_cmd_move(long delta, int steps) {
  return sc_move_by(delta, steps, &g_abort, cli_print_message) != 0;
}

/* FlexColor's page burst (sc_standard_pages); verbose prints each page's
 * first bytes, errors are always printed. */
int cli_read_pages(int verbose) {
  size_t i;
  for(i = 0; i < SC_STANDARD_PAGE_COUNT; i++) {
    const sc_page* page = &sc_standard_pages[i];
    uint8_t buf[1024];
    int r, j;
    r = sc_read_page(page, buf);
    if(r < 0) {
      printf("%s: %s\n", page->name, io_error_text(r));
      continue;
    }
    if(!verbose) continue;
    printf("%s (%02x/%06lx, %u bytes):", page->name, page->id,
           (unsigned long)page->offset, page->length);
    for(j = 0; j < r && j < 48; j++) printf(" %02x", buf[j]);
    printf("%s\n", r > 48 ? " ..." : "");
  }
  return 0;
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
  memcpy(cdb, CDB_GRAB, sizeof cdb);
  /* the 16-bit block length, high byte first */
  cdb[7] = (uint8_t)(blklen >> 8);
  cdb[8] = (uint8_t)(blklen & 0xff);
  for(b = 0; b < blocks; b++) {
    int r = io_send_command(cdb, 10, IO_FROM_DEVICE, buf, blklen,
                            SC_COMMAND_TIMEOUT_MS);
    if(r < 0) {
      printf("grab %ld: %s, stopping\n", b, io_error_text(r));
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

/* GET WINDOW (0x25, handler 3000:22ee): the firmware writes the live CCD
 * (8ed8) and lens (8ee0) positions big-endian at @56/@60 of its window
 * buffer and returns it. Length in CDB bytes 6-7, as SET WINDOW. */
int cli_cmd_getwin(void) {
  uint8_t buf[SC_WINDOW_LENGTH];
  int r, i;
  memset(buf, 0, SC_WINDOW_LENGTH);
  r = io_send_command(CDB_GET_WINDOW, 10, IO_FROM_DEVICE, buf, SC_WINDOW_LENGTH,
                      SC_COMMAND_TIMEOUT_MS);
  if(r < 0) {
    printf("getwin: %s\n", io_error_text(r));
    return 1;
  }
  printf("getwin: %d bytes", r);
  for(i = 0; i < r && i < 0x54; i++)
    printf("%s %02x", i % 16 == 0 ? "\n  " : "", buf[i]);
  printf("\n  @56 ccd %" PRIu32 " @60 lens %" PRIu32 "\n",
         ft_read_big_endian32(buf, F_CCD), ft_read_big_endian32(buf, F_OPTIC));
  return 0;
}
