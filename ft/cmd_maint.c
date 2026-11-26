/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft maint: one whitelisted microcode maintenance packet (maint.h builds
 * them: port or memory write, peek) while the scanner is idle, and the
 * flash backup dump. Writes complete on the bus before the scanner acts
 * on them, so "sent" proves nothing: check with a peek. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "io_scsi.h"
#include "maint.h"
#include "sc_commands.h"

/* bus silence after a maintenance write */
#define SETTLE_MS 3000
/* the flash dump: E000:0000..F000:FFFF (128 KiB), then the loader
 * C000:0000..7FFF */
#define FLASH_DUMP_BYTES (2 * 0x10000 + MAINT_LOADER_BYTES)
#define IDLE_TIMEOUT_MS 10000
#define IDLE_POLL_MS 200
/* report progress every 16 KiB */
#define PROGRESS_EVERY 0x4000

/* Polls until idle (0000), printing every status. Poll 0800 = flag 7639
 * "3b/24 command pending" (the reply is 08 00 while it is set), not a
 * motor state. 0, or 1 after 10 s (said why). */
static int wait_idle(void) {
  uint32_t start_ms = io_now_ms();
  for(;;) {
    int32_t status = sc_poll_once();
    printf("  poll %04" PRIx32 " %s\n", status < 0 ? 0 : (uint32_t)status,
           status < 0 ? "poll failed" : sc_poll_name((uint32_t)status));
    fflush(stdout);
    if(status == 0x0000) return 0;
    if(io_now_ms() - start_ms > IDLE_TIMEOUT_MS) {
      printf(
        "not idle after 10 s: STOP, power-cycle and re-upload "
        "(README: Maintenance writes)\n");
      fflush(stdout);
      return 1;
    }
    io_sleep_ms(IDLE_POLL_MS);
  }
}

/* One poll: 0 when the scanner is idle right now, else 1 (refusing,
 * said why). */
static int check_idle(void) {
  int32_t status = sc_poll_once();
  if(status != 0x0000) {
    fprintf(stderr, "maint: scanner not idle (%04" PRIx32 " %s); refusing\n",
            status < 0 ? 0 : (uint32_t)status,
            status < 0 ? "poll failed" : sc_poll_name((uint32_t)status));
    return 1;
  }
  return 0;
}

/* Reads the non-volatile memory into image (FLASH_DUMP_BYTES) in 1 KiB
 * READ BUFFER pieces; the first is byte for byte FlexColor's "buffer
 * e0/400" read. Reads only. Checks idle first. Returns the bytes read
 * (FLASH_DUMP_BYTES), or -1 (said why; after a failed read it waits for
 * idle). */
static int32_t read_flash(uint8_t* image) {
  static const struct {
    uint32_t segment;
    uint32_t length;
  } parts[] = {
    {0xe000, 0x10000},
    {0xf000, 0x10000},
    {0xc000, MAINT_LOADER_BYTES},
  };
  uint32_t at = 0;

  if(check_idle() != 0) return -1;
  for(size_t p = 0; p < sizeof parts / sizeof parts[0]; p++) {
    uint32_t segment = parts[p].segment;
    for(uint32_t offset = 0; offset < parts[p].length;
        offset += MAINT_MAX_PEEK_BYTES) {
      uint8_t command[10];
      ft_err error;
      if(cli_build_memory_read(segment, offset, MAINT_MAX_PEEK_BYTES, command,
                               &error) < 0) {
        fprintf(stderr, "%s\n", error.message);
        return -1;
      }
      int32_t response =
        io_send_command(command, 10, IO_FROM_DEVICE, image + at,
                        MAINT_MAX_PEEK_BYTES, SC_COMMAND_TIMEOUT_MS);
      if(response != MAINT_MAX_PEEK_BYTES) {
        printf("%04" PRIx32 ":%04" PRIx32
               ": %s; dump incomplete, nothing written\n",
               segment, offset,
               response < 0 ? io_error_text(response) : "short read");
        fflush(stdout);
        wait_idle();
        return -1;
      }
      at += MAINT_MAX_PEEK_BYTES;
      if(offset % PROGRESS_EVERY == PROGRESS_EVERY - MAINT_MAX_PEEK_BYTES) {
        printf("  %04" PRIx32 ":%04" PRIx32 " done\n", segment, offset);
        fflush(stdout);
      }
    }
  }
  /* safe: at is FLASH_DUMP_BYTES, far below 2^31 */
  return (int32_t)at;
}

int32_t cli_maint_peek(const uint8_t command[10], uint8_t* buffer,
                       uint32_t length) {
  memset(buffer, 0, length);
  return io_send_command(command, 10, IO_FROM_DEVICE, buffer, length,
                         SC_COMMAND_TIMEOUT_MS);
}

/* maint dump-flash <file>: the non-volatile memory, as a backup in case a
 * flash is ever damaged. File layout: E000:0000..F000:FFFF (upper chip
 * select: parameter flash, Faul Pixs, reset stub; 128 KiB), then
 * C000:0000..7FFF (loader ROM, chip select 3; 32 KiB). 1 KiB READ BUFFER
 * pieces; the first is byte for byte FlexColor's "buffer e0/400" read.
 * Reads only; run it twice and compare the files. */
static int maint_dump_flash(const char* path) {
  static uint8_t img[FLASH_DUMP_BYTES];
  unsigned long sum = 0, fnv = 2166136261UL;
  size_t at, i;
  FILE* f;
  int32_t got = read_flash(img);

  if(got < 0) return 1;
  at = (size_t)got;
  for(i = 0; i < at; i++) {
    sum += img[i];
    fnv = ((fnv ^ img[i]) * 16777619UL) & 0xffffffffUL;
  }
  f = fopen(path, "wb");
  if(!f || fwrite(img, 1, at, f) != at) {
    perror(path);
    if(f) fclose(f);
    return 1;
  }
  fclose(f);
  printf("wrote %s: %lu bytes, sum %08lx, fnv1a %08lx\n", path,
         (unsigned long)at, sum & 0xffffffffUL, fnv);
  printf("E000:0400: \"%.16s\" (Faul Pixs header)\n", (const char*)img + 0x400);
  printf("F000:FFF0:");
  for(i = 0x1fff0; i < 0x20000; i++) printf(" %02x", img[i]);
  printf(" (reset vector)\n");
  for(i = 0x20000; i + 11 <= at; i++)
    if(memcmp(img + i, "SCSI Loader", 11) == 0) break;
  if(i + 11 <= at)
    printf("C000:%04lx: \"SCSI Loader\" (loader identity)\n",
           (unsigned long)(i - 0x20000));
  else
    printf("no \"SCSI Loader\" string in C000:0000..7FFF\n");
  return wait_idle();
}

/* maint io <0x342|0x344> <byte> --confirm
 * maint mem 4000:<off> <hexbytes> --confirm
 * maint peek <3000|4000|c000|e000|f000>:<off> <len>
 * maint dump-flash <file>
 * One whitelisted microcode maintenance packet (maint.c), only while the
 * scanner is idle. Writes complete on the bus before the device acts on
 * them, so "send ok" proves nothing: check with peek. */
int cli_cmd_maint(int argc, char** argv) {
  /* buf holds a peek reply (<= MAINT_MAX_PEEK_BYTES) or a write packet
   * (MAINT_HEADER_BYTES + MAINT_MAX_DATA_BYTES, smaller) */
  uint8_t cdb[10], buf[MAINT_MAX_PEEK_BYTES], data[MAINT_MAX_DATA_BYTES];
  ft_err e;
  int len, i, r, peek = 0;
  unsigned seg = 0, off = 0;
  size_t n = 0;

  if(argc == 2 && strcmp(argv[0], "dump-flash") == 0)
    return maint_dump_flash(argv[1]);
  if(argc == 3 && strcmp(argv[0], "peek") == 0) {
    unsigned long cnt = strtoul(argv[2], NULL, 0);
    if(sscanf(argv[1], "%x:%x", &seg, &off) != 2) {
      fprintf(stderr, "maint: address must be seg:off in hex\n");
      return 2;
    }
    len =
      cli_build_memory_read(seg, off, (size_t)cnt, cdb, &e) < 0 ? -1 : (int)cnt;
    peek = 1;
  } else if(argc == 4 &&
            strcmp(argv[3], "--confirm") == 0 &&
            strcmp(argv[0], "io") == 0) {
    unsigned long port = strtoul(argv[1], NULL, 0);
    unsigned long val = strtoul(argv[2], NULL, 0);
    if(val > 0xff) {
      fprintf(stderr, "maint: byte > 0xff\n");
      return 2;
    }
    len = cli_build_port_write((unsigned)port, (unsigned char)val, cdb, buf,
                               sizeof buf, &e);
  } else if(argc == 4 &&
            strcmp(argv[3], "--confirm") == 0 &&
            strcmp(argv[0], "mem") == 0) {
    const char* h = argv[2];
    if(sscanf(argv[1], "%x:%x", &seg, &off) != 2) {
      fprintf(stderr, "maint: address must be seg:off in hex\n");
      return 2;
    }
    while(h[0] && h[1] && n < sizeof data) {
      unsigned b;
      if(sscanf(h, "%2x", &b) != 1) break;
      data[n++] = (uint8_t)b;
      h += 2;
    }
    if(*h) {
      fprintf(stderr, "maint: bad hex bytes\n");
      return 2;
    }
    len = cli_build_memory_write(seg, off, data, n, cdb, buf, sizeof buf, &e);
  } else {
    fprintf(stderr,
            "maint io <0x342|0x344> <byte> --confirm\n"
            "maint mem 4000:<off> <hexbytes> --confirm\n"
            "maint peek <3000|4000|c000|e000|f000>:<off> <len>\n"
            "maint dump-flash <file>\n");
    return 2;
  }
  if(len < 0) {
    fprintf(stderr, "%s\n", e.message);
    return 2;
  }

  if(check_idle()) return 1;
  printf("cdb:");
  for(i = 0; i < 10; i++) printf(" %02x", cdb[i]);
  printf("\n");

  if(peek) {
    r = cli_maint_peek(cdb, buf, (uint32_t)len);
    if(r < 0) {
      printf("peek: %s\n", io_error_text(r));
      return 1;
    }
    for(i = 0; i < r; i++) {
      if(i % 16 == 0) printf("%s%04x:%04x", i ? "\n" : "", seg, off + i);
      printf(" %02x", buf[i]);
    }
    printf("\n");
    return wait_idle();
  }

  printf("data:");
  for(i = 0; i < len; i++) printf(" %02x", buf[i]);
  printf("\n");
  r = io_send_command(cdb, 10, IO_TO_DEVICE, buf, (uint32_t)len,
                      SC_COMMAND_TIMEOUT_MS);
  printf("send: %s\n", r < 0 ? io_error_text(r) : "ok (check with peek)");
  if(r < 0) return 1;
  /* The completed 3b sets "pending" (7639, poll 0800) and the main loop
   * runs it only while the last CDB opcode (8f42) is still 3b: any
   * command sent before that (a poll) overwrites 8f42, the packet is
   * never run and 7639 stays set until the next scan. So stay off the bus
   * for SETTLE_MS first, then wait for idle. */
  io_sleep_ms(SETTLE_MS);
  if(wait_idle()) {
    printf("still pending: the write was probably NOT executed\n");
    return 1;
  }
  return 0;
}
