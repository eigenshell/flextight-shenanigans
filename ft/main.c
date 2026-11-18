/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * main.c — ft, the FlexTight II (Precision II) proof-of-concept console
 * tool.
 *
 * Talks to the scanner directly (io_scsi.h): on Windows through the
 * Microsoft scsiscan.sys driver, replicating the exact 44-byte SRB + ioctl
 * 0x190012 transport that FlexColor.exe uses (validated against 67k+ hooked
 * DeviceIoControl calls, sessions 2-6; io_scsi_win.c), on Linux through
 * SG_IO on the scanner's /dev/sgN (io_scsi_posix.c).
 *
 * Standalone process: FlexColor must be CLOSED (the driver opens exclusively;
 * CreateFile fails with ERROR_ACCESS_DENIED otherwise — that's the check).
 *
 * Build: Windows 32-bit (i686-w64-mingw32-gcc or cl), see build.bat;
 * Linux: make (Makefile).
 *
 * Device: the scanner answers on all 8 LUNs of its target, so Windows makes
 * several \\.\ScannerN; only one is live (session-4 box: Scanner4). The
 * others fail every command with UNEXPECTED_BUS_FREE.
 * sc_find_and_open_scanner() picks the one whose INQUIRY says Imacon.
 *
 * SAFETY: every descriptor sent is one FlexColor sent, byte for byte. The
 * only fields ever patched are the resolution (BE u32 @10, goto/move on the
 * idle template) and the start line (BE u32 @18, scan -y; FlexColor's own
 * 3f frames differ only there), both clamped to ranges FlexColor used, plus
 * the window and lens/CCD fields of synthesized crops (crop) and the -p/-l
 * overrides, each within the values FlexColor sent. Park is FlexColor's
 * shutdown descriptor.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_internal.h"
#include "ft_upload.h"
#include "ft_version.h"
#include "io_host.h"
#include "io_scsi.h"
#include "sc_motion.h"
#include "sc_stream.h"

int cli_parse_pos(const char* v) {
  long a, b;
  if(sscanf(v, "%ld,%ld", &a, &b) != 2) {
    fprintf(stderr, "-p wants <ccd>,<lens>\n");
    return 1;
  }
  if(!cli_pos_ok(a, b)) return 1;
  g_ccd = a;
  g_optic = b;
  return 0;
}

int cli_parse_lamp(const char* v) {
  char* end;
  long l = strtol(v, &end, 10);
  if(*end || !(l >= 0 && l <= 255)) {
    fprintf(stderr, "-l wants a lamp level 0..255\n");
    return 1;
  }
  g_lamp = (int)l;
  return 0;
}

/* Ctrl+C / Ctrl+Break (scan, crop, park, goto, move, live): read_flood
 * stops, cmd_scan still sends the end descriptor, and no new scan starts. */
volatile int g_abort;

/* The first scan of the process holds at least this long before its
 * calibration, whatever the caller asks (lamp warm-up). An automatic
 * microcode upload (a power-up: the lamp is cold) raises it to
 * FIRST_HOLD_COLD. */
uint32_t g_first_hold = 10000;

/* -h: hold before calibration, 0..120 s */
int cli_parse_hold(const char* v, uint32_t* ms) {
  char* end;
  long s = strtol(v, &end, 10);
  if(end == v || *end || !(s >= 0 && s <= 120)) {
    fprintf(stderr, "-h wants a hold of 0..120 s\n");
    return 1;
  }
  *ms = (uint32_t)s * 1000;
  return 0;
}

/* The open scanner answered as its loader (kept INQUIRY answer, nothing
 * sent): it needs the microcode first. */
static bool scanner_is_loader(void) {
  uint8_t inquiry_response[SC_KEPT_INQUIRY_LENGTH];
  int32_t inquiry_length = sc_get_kept_inquiry(inquiry_response);
  /* safe: the kept length is never negative */
  return ft_is_loader(inquiry_response, (size_t)inquiry_length);
}

/* ftio's words on stdout, where it always printed them (busreset) */
static void print_out(void* context, const char* text) {
  (void)context;
  fputs(text, stdout);
}

/* ftio's words on a failed start, as ft's own error */
static void print_start_failure(void* context, const char* text) {
  (void)context;
  fprintf(stderr, "ft: %s", text);
}

/* Rest position = FlexColor's own shutdown descriptor (sc_park). */
static int cmd_park(void) { return sc_park(cli_print_message) != 0; }

int main(int argc, char** argv) {
  const char* cmd;
  int rc = 0, i, k;

  /* first: no device, no focus.txt */
  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ft %s\n", FT_VERSION);
    return 0;
  }
  /* --progress, --microcode PATH and --device PATH anywhere: taken out
   * before the commands parse argv */
  for(i = k = 1; i < argc; i++)
    if(strcmp(argv[i], "--progress") == 0)
      g_progress = 1;
    else if(strcmp(argv[i], "--probe") == 0 && i + 1 < argc) {
      if(sc_parse_probes(argv[++i])) {
        fprintf(stderr, "ft: --probe L[:igp][,L...]\n");
        return 2;
      }
    } else if(strcmp(argv[i], "--stall") == 0 && i + 1 < argc) {
      long stall_line;
      unsigned long ms;
      if(sscanf(argv[++i], "%ld:%lu", &stall_line, &ms) != 2) {
        fprintf(stderr, "ft: --stall L:ms\n");
        return 2;
      }
      sc_set_stall(stall_line, (uint32_t)ms);
    } else if(strcmp(argv[i], "--microcode") == 0) {
      if(i + 1 >= argc) {
        fprintf(stderr, "ft: --microcode needs a path\n");
        return 2;
      }
      g_microcode = argv[++i];
    } else if(strcmp(argv[i], "--device") == 0) {
      if(i + 1 >= argc) {
        fprintf(stderr, "ft: --device needs a path\n");
        return 2;
      }
      io_set_device_path(argv[++i]);
    } else
      argv[k++] = argv[i];
  argc = k;
  argv[argc] = NULL;
  cli_load_lens();
  if(argc < 2) {
    fprintf(
      stderr,
      "usage: ft <command> [args]\n"
      "  inquiry            identity (run first)\n"
      "  poll [n]           n ScannerReady polls (default 10)\n"
      "  win                one SetWindow exchange (idle template), hexdump\n"
      "  getwin             GET WINDOW: live CCD/lens positions (@56/@60)\n"
      "  park               rest position (FlexColor's shutdown descriptor)\n"
      "  goto <ppi*10000>   idle template with @10 set, 0..63000000\n"
      "  move <+/-d> [n]    n relative @10 steps of d (max 5000000, 50 "
      "steps)\n"
      "  stop               end-of-scan descriptor x2 (FlexColor end/Stop)\n"
      "  pages              read the standard ReadBuffer pages\n"
      "  grab <n> [len]     n ReadExt blocks (default len 3996) -> grab.raw\n"
      "  scan [preset] [-n lines] [-y line] [-f frame] [-h hold_s] [-o "
      "file]\n"
      "                     presets: preview (525 ppi), 2000, 1000, 3f (630 "
      "ppi);\n"
      "                     preview1000, preview1500: whole-holder previews "
      "at\n"
      "                     the 6000 crop optics (-n, -h, -l, -o only)\n"
      "                     -n stop after n lines (default: the whole "
      "window)\n"
      "                     -y start line along the strip (holder-clamped)\n"
      "                     -f 3f frame 1-6, or 0 = whole strip "
      "(frameN.raw)\n"
      "                     -h hold before calibration, 0..120 s (default "
      "10; 35 cold)\n"
      "                     -p <ccd>,<lens> positions @56/@60 (clamped to\n"
      "                        FlexColor's values, lens - CCD >= 150000)\n"
      "                     -l <0..255> lamp level @76 (scans send 0)\n"
      "                     -> scan.raw (+ .cal 250 calibration lines, "
      ".txt)\n"
      "  crop <ppi> <x> <y> <w> <h> [-b bin] [-n lines] [-h s] [-p "
      "ccd,lens]\n"
      "       [-l lamp] [-o file]\n"
      "                     SYNTHESIZED window in mm at any ppi (525..6300)\n"
      "                     -b CCD px per output px (default the fastest);\n"
      "                        smaller = lower magnification, more light\n"
      "                     -> crop.raw (+ .cal .faul .txt)\n"
      "  maint io <0x342|0x344> <byte> --confirm\n"
      "  maint mem 4000:<off> <hexbytes> --confirm   (4000:7640..76bb)\n"
      "  maint peek <3000|4000|c000|e000|f000>:<off> <len>   (len <= 0x400)\n"
      "  maint dump-flash <file>   E000..FFFF + loader C000..C7FF backup "
      "(reads)\n"
      "                     one whitelisted microcode maintenance write or\n"
      "                     memory read, idle only; everything else is\n"
      "                     refused (README: Maintenance writes)\n"
      "  live poke <hexoff> <hexbytes> [settle_ms]   (1..4 bytes)\n"
      "                     live-mode write to 4000:<hexoff> + read back\n"
      "                     (test H10); only 7557+1/2, 8ed4/8edc/8ee4/\n"
      "                     8eee+4; scan state 36 or 8 only; settle\n"
      "                     default 10 ms\n"
      "  upload [file]      MICROCOD.3XX upload (loader mode only!); file:\n"
      "                     as --microcode\n"
      "  --version          ft's release (no device needed)\n"
      "  --progress         (scan, crop) no line counter; machine-readable\n"
      "                     progress lines instead "
      "(libft/core/ft_progress.h):\n"
      "                     begin (an automatic upload), end (scan)\n"
      "  --probe L[:igp],.. (scan, crop) at image line L: INQUIRY (i), GET\n"
      "                     WINDOW (g), peek drum 4000:8ed0 (p); default i\n"
      "  --stall L:ms       (scan, crop) stop reading for ms at image line "
      "L\n"
      "  --microcode PATH   the MICROCOD.3XX to upload (default: beside\n"
      "                     ft.exe, then the current directory)\n"
      "  --device PATH      probe only this device (Linux: e.g. /dev/sg1;\n"
      "                     default: every " IO_SCANNER_DEVICE_NAME
      " whose vendor is\n"
      "                     Imacon)\n"
      "\n"
      "After a power-up the scanner answers as its loader (\"SCSI "
      "Loader\"):\n"
      "every command but inquiry and upload then uploads the microcode\n"
      "first, finds it again (it can move to another \\\\.\\ScannerN) and\n"
      "carries on.\n"
      "CLOSE FlexColor first. Motion is slow and clamped. The first scan of "
      "a\n"
      "run holds at least 10 s (35 s after an automatic microcode upload).\n"
      "Ctrl+C: scans (scan, crop) stop at the next line read\n"
      "and send END; park and goto finish their current move (Ctrl+C is "
      "held\n"
      "until then); move stops before its next step. Nothing new starts.\n");
    return 2;
  }
  cmd = argv[1];

  io_host_init();
  if(io_scsi_init(print_start_failure, NULL) != 0) return 1;

  /* every command needs a live device */
  if(sc_find_and_open_scanner(SC_PREFER_MICROCODE, cli_print_inquiry_answer,
                              cli_print_message)
       .device_handle == IO_NO_SCANNER) {
    fprintf(stderr, "ft: no " IO_SCANNER_DEVICE_NAME
                    " answered as Imacon. Is the scanner powered,\n"
                    "and FlexColor (or anything else holding it) closed?\n");
    return 1;
  }

  if(strcmp(cmd, "inquiry") == 0 || strcmp(cmd, "devices") == 0) {
    rc = cli_cmd_inquiry();
  } else {
    /* commands that scan or move: Ctrl+C stops at the next safe point
     * (end handshake sent, no new scan or move) instead of killing
     * the process mid-scan */
    if(strcmp(cmd, "scan") == 0 ||
       strcmp(cmd, "crop") == 0 ||
       strcmp(cmd, "park") == 0 ||
       strcmp(cmd, "goto") == 0 ||
       strcmp(cmd, "move") == 0 ||
       strcmp(cmd, "live") == 0) {
      if(io_catch_ctrl_c(&g_abort) != 0) {
        fprintf(stderr, "ft: cannot catch Ctrl+C\n");
        return 1;
      }
    }

    if(0) {
    } else if(strcmp(cmd, "upload") != 0 &&
              scanner_is_loader() &&
              (rc = cli_auto_upload()) != 0) {
      /* still the loader: the command does not run */
    } else if(strcmp(cmd, "poll") == 0) {
      int n = argc > 2 ? atoi(argv[2]) : 10;
      rc = cli_cmd_poll(n, n > 20);
    } else if(strcmp(cmd, "getwin") == 0) {
      rc = cli_cmd_getwin();
    } else if(strcmp(cmd, "win") == 0) {
      rc = cli_cmd_win();
    } else if(strcmp(cmd, "park") == 0) {
      rc = cmd_park();
    } else if(strcmp(cmd, "move") == 0 && argc > 2) {
      rc = cli_cmd_move(atol(argv[2]), argc > 3 ? atoi(argv[3]) : 1);
    } else if(strcmp(cmd, "goto") == 0 && argc > 2) {
      rc = cli_cmd_goto(atol(argv[2]));
    } else if(strcmp(cmd, "busreset") == 0) {
      rc = io_bus_reset(print_out, NULL) == 0 ? 0 : 1;
    } else if(strcmp(cmd, "scanstop") == 0) {
      rc = cli_cmd_scanstop();
    } else if(strcmp(cmd, "stop") == 0) {
      rc = cli_cmd_stop();
    } else if(strcmp(cmd, "pages") == 0) {
      rc = cli_read_pages(1);
    } else if(strcmp(cmd, "grab") == 0 && argc > 2) {
      rc = cli_cmd_grab(atol(argv[2]),
                        argc > 3 ? (uint16_t)atoi(argv[3]) : 3996, "grab.raw");
    } else if(strcmp(cmd, "crop") == 0) {
      rc = cli_cmd_crop(argc - 2, argv + 2);
    } else if(strcmp(cmd, "scan") == 0) {
      rc = cli_scan_args(argc - 2, argv + 2);
    } else if(strcmp(cmd, "maint") == 0) {
      rc = cli_cmd_maint(argc - 2, argv + 2);
    } else if(strcmp(cmd, "live") == 0) {
      rc = cli_cmd_live(argc - 2, argv + 2);
    } else if(strcmp(cmd, "upload") == 0) {
      rc = cli_cmd_upload(argc > 2 ? argv[2] : g_microcode);
    } else {
      fprintf(stderr,
              "ft: unknown command '%s' (try without args "
              "for usage)\n",
              cmd);
      rc = 2;
    }
  }

  if(strcmp(cmd, "scan") == 0)
    cli_pg_end(rc == 0   ? FT_PROGRESS_OK
               : g_abort ? FT_PROGRESS_STOPPED
                         : FT_PROGRESS_FAILED);
  if(g_io_scanner != IO_NO_SCANNER) io_close_scanner(g_io_scanner);
  return rc;
}
