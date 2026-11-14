/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The scanner's single commands (inquiry, poll, win, stop, goto, move,
 * pages, live, grab, getwin, upload), each a thin wrapper around Sancho,
 * and the automatic microcode upload after a power-up. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_endian.h"
#include "ft_upload.h"
#include "sc_commands.h"
#include "sc_firmware.h"
#include "sc_internal.h"
#include "sc_live.h"
#include "sc_motion.h"

int cli_cmd_inquiry(void) {
  BYTE buf[SC_INQUIRY_LENGTH];
  int r, i;
  r = sc_inquiry(buf);
  if(r < 0) {
    printf("INQUIRY: %s\n", scsi_error_text(r));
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
      printf("poll %d: %s\n", i, scsi_error_text(v));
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
static int win_exchange(BYTE desc[84], int trace) {
  BYTE send[84];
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
int cli_send_win(const BYTE* tmpl, const char* label) {
  int r = sc_send_window(tmpl);
  if(r < 0) printf("SetWindow (%s): %s\n", label, scsi_error_text(r));
  return r < 0 ? 1 : 0;
}

int cli_cmd_win(void) {
  BYTE desc[84];
  int r;
  memcpy(desc, IDLE_WIN, 84);
  r = win_exchange(desc, 1);
  if(r < 0) {
    printf("SetWindow: %s\n", scsi_error_text(r));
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
  printf("end of scan (END_WIN x2)\n");
  return cli_send_win(END_WIN, "end") || cli_send_win(END_WIN, "end");
}

/* 0xdb ScanStop: in FlexColor's opcode table (kHwiScanStop) but never seen
 * on the wire; 6-byte by the CDB length rule, no data phase. */
int cli_cmd_scanstop(void) {
  /* scsiscan rejects a NULL carrier (GLE 87): try no-data flags with a
   * dummy buffer first, then a 2-byte data-in. */
  int r = sc_scan_stop_no_data();
  printf("ScanStop (no data): %s\n", r >= 0 ? "ok" : scsi_error_text(r));
  if(r < 0) {
    r = sc_scan_stop_data_in();
    printf("ScanStop (2-byte in): %s\n", r >= 0 ? "ok" : scsi_error_text(r));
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
    BYTE buf[1024];
    int r, j;
    r = sc_read_page(page, buf);
    if(r < 0) {
      printf("%s: %s\n", page->name, scsi_error_text(r));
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

/* live poke <hexoff> <hexbytes> [settle_ms]
 * Test H10 (notes/handoff-live-mode-focus-test.md): write a few bytes to
 * scanner memory 4000:<hexoff> while a scan runs, then read them back.
 * Only the live whitelist is allowed (libft ft_build_live_write). Unlike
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
  uint32_t settle_ms = SC_LIVE_DEFAULT_SETTLE_MS;
  if(argc == 4) {
    settle_ms = (uint32_t)strtoul(argv[3], NULL, 10);
  }

  /* Ask for the scan state now (the INQUIRY from opening is stale). */
  int32_t scan_state = sc_live_read_scan_state();
  if(scan_state != SC_LIVE_STATE_SCANNING && scan_state != SC_LIVE_STATE_IDLE) {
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
  sc_live_result result = sc_live_poke_and_verify(
    (uint32_t)offset, data, length, read_back, &scsi_code, &error, settle_ms);

  printf("wrote 4000:%04lx:", offset);
  for(uint32_t i = 0; i < length; i++) {
    printf(" %02x", data[i]);
  }
  printf("  (settle %u ms)\n", (unsigned)settle_ms);

  int exit_code = 1;
  switch(result) {
    case SC_LIVE_OK:
      printf("read back: same bytes: PASS\n");
      exit_code = 0;
      break;
    case SC_LIVE_REFUSED:
      fprintf(stderr, "%s\n", error.message);
      exit_code = 2;
      break;
    case SC_LIVE_SEND_FAILED:
      printf("write: %s\n", scsi_error_text(scsi_code));
      break;
    case SC_LIVE_PEEK_FAILED:
      printf("read back: %s\n", scsi_error_text(scsi_code));
      break;
    case SC_LIVE_MISMATCH:
      printf("read back:");
      for(uint32_t i = 0; i < length; i++) {
        printf(" %02x", read_back[i]);
      }
      printf("  MISMATCH: write lost or not run yet\n");
      break;
  }
  return exit_code;
}

int cli_cmd_grab(long blocks, WORD blklen, const char* out) {
  BYTE cdb[10];
  BYTE* buf;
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
  memcpy(cdb, CDB_GRAB, 10);
  cdb[7] = (BYTE)(blklen >> 8);
  cdb[8] = (BYTE)(blklen & 0xff);

  f = fopen(out, "wb");
  if(!f) {
    perror(out);
    free(buf);
    return 1;
  }

  for(b = 0; b < blocks; b++) {
    int r =
      scsi_send_command(cdb, 10, SCSI_FROM_DEVICE, buf, blklen, TIMEOUT_MS);
    if(r < 0) {
      printf("grab %ld: %s, stopping\n", b, scsi_error_text(r));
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
  static const BYTE cdb[10] = {0x25, 0, 0, 0, 0, 0, 0, 0x54, 0, 0};
  BYTE buf[0x100];
  int r, i;
  memset(buf, 0, sizeof buf);
  r = scsi_send_command(cdb, 10, SCSI_FROM_DEVICE, buf, 0x54, TIMEOUT_MS);
  if(r < 0) {
    printf("getwin: %s\n", scsi_error_text(r));
    return 1;
  }
  printf("getwin: %d bytes", r);
  for(i = 0; i < r && i < 0x54; i++)
    printf("%s %02x", i % 16 == 0 ? "\n  " : "", buf[i]);
  printf("\n  @56 ccd %" PRIu32 " @60 lens %" PRIu32 "\n",
         ft_read_big_endian32(buf, F_CCD), ft_read_big_endian32(buf, F_OPTIC));
  return 0;
}

/* MICROCOD.3XX upload (sc_upload_microcode): 1 when it failed */
static int upload_microcode(const char* file) {
  return sc_upload_microcode(file, cli_print_message,
                             cli_print_inquiry_answer) != 0;
}

/* The MICROCOD.3XX to upload into path (sc_find_microcode); 0, or 1
 * with the paths tried on stderr. Nothing else is ever tried. */
static int find_microcode(char* path, size_t cap) {
  return sc_find_microcode(path, cap, cli_print_message) != 0;
}

int cli_cmd_upload(const char* file) {
  char path[FT_UPLOAD_PATH_BYTES];
  if(!file) {
    if(find_microcode(path, sizeof path)) return 1;
    file = path;
  }
  return upload_microcode(file);
}

/* main, before every command but upload and inquiry: the scanner answers
 * as its loader after a power-up; upload the microcode (as FlexColor
 * does at its start) and carry on on the microcode's handle. */
int cli_auto_upload(void) {
  char path[FT_UPLOAD_PATH_BYTES];
  fflush(stdout); /* the probe's lines first in a pipe */
  fprintf(stderr,
          "ft: the scanner is in its loader (\"%.16s\", "
          "after a power-up): uploading its microcode first\n",
          g_inq + 16);
  if(find_microcode(path, sizeof path)) return 1;
  fprintf(stderr, "ft: microcode %s\n", path);
  cli_pg_begin(FT_PROGRESS_UPLOAD, 1);
  if(upload_microcode(path)) {
    fprintf(stderr,
            "ft: the microcode upload failed (above); the "
            "command did not run\n");
    return 1;
  }
  fprintf(stderr, "ft: microcode running; carrying on\n");
  g_first_hold = FIRST_HOLD_COLD; /* after a power-up: lamp cold */
  return 0;
}
