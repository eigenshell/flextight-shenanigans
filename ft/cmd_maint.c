/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft maint: one whitelisted microcode maintenance packet (port or memory
 * write, peek) while the scanner is idle, and the flash backup dump. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_maint.h"
#include "io_scsi.h"
#include "sc_maint.h"

/* Poll until idle (sc_maint_wait_idle), printing every status; 1 after
 * 10 s. */
static int maint_wait_idle(void) {
  return sc_maint_wait_idle(cli_print_message) != 0;
}

/* maint dump-flash <file>: the non-volatile memory, as a backup in case a
 * flash is ever damaged. File layout: E000:0000..F000:FFFF (upper chip
 * select: parameter flash, Faul Pixs, reset stub; 128 KiB), then
 * C000:0000..7FFF (loader ROM, chip select 3; 32 KiB). 1 KiB READ BUFFER
 * pieces; the first is byte for byte FlexColor's "buffer e0/400" read.
 * Reads only; run it twice and compare the files. */
static int maint_dump_flash(const char* path) {
  static uint8_t img[SC_FLASH_DUMP_BYTES];
  unsigned long sum = 0, fnv = 2166136261UL;
  size_t at, i;
  FILE* f;
  int32_t got = sc_maint_read_flash(img, cli_print_message);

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
  return maint_wait_idle();
}

/* maint io <0x342|0x344> <byte> --confirm
 * maint mem 4000:<off> <hexbytes> --confirm
 * maint peek <3000|4000|c000|e000|f000>:<off> <len>
 * maint dump-flash <file>
 * One whitelisted microcode maintenance packet (libft/core/ft_maint.c), only
 * while the scanner is idle. Writes complete on the bus before the device
 * acts on them, so "send ok" proves nothing: check with peek. */
int cli_cmd_maint(int argc, char** argv) {
  /* buf holds a peek reply (<= FT_MAINT_MAX_PEEK_BYTES) or a write packet
   * (FT_MAINT_HEADER_BYTES + FT_MAINT_MAX_DATA_BYTES, smaller) */
  uint8_t cdb[10], buf[FT_MAINT_MAX_PEEK_BYTES], data[FT_MAINT_MAX_DATA_BYTES];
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
      ft_build_memory_read(seg, off, (size_t)cnt, cdb, &e) < 0 ? -1 : (int)cnt;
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
    len = ft_build_port_write((unsigned)port, (unsigned char)val, cdb, buf,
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
    len = ft_build_memory_write(seg, off, data, n, cdb, buf, sizeof buf, &e);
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

  if(sc_maint_check_idle(cli_print_message)) return 1;
  printf("cdb:");
  for(i = 0; i < 10; i++) printf(" %02x", cdb[i]);
  printf("\n");

  if(peek) {
    r = sc_maint_peek(cdb, buf, (uint32_t)len);
    if(r < 0) {
      printf("peek: %s\n", io_error_text(r));
      return 1;
    }
    for(i = 0; i < r; i++) {
      if(i % 16 == 0) printf("%s%04x:%04x", i ? "\n" : "", seg, off + i);
      printf(" %02x", buf[i]);
    }
    printf("\n");
    return maint_wait_idle();
  }

  printf("data:");
  for(i = 0; i < len; i++) printf(" %02x", buf[i]);
  printf("\n");
  r = sc_maint_send(cdb, buf, (uint32_t)len);
  printf("send: %s\n", r < 0 ? io_error_text(r) : "ok (check with peek)");
  if(r < 0) return 1;
  /* sc_maint_await_write: stay off the bus, then wait for idle */
  if(sc_maint_await_write(cli_print_message)) {
    printf("still pending: the write was probably NOT executed\n");
    return 1;
  }
  return 0;
}
