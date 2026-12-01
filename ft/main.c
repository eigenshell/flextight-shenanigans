/* SPDX-License-Identifier: GPL-2.0-or-later */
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

int cli_parse_pos(const char* v) {
  long a, b;
  if(sscanf(v, "%ld,%ld", &a, &b) != 2) {
    fprintf(stderr, "-p wants <ccd>,<lens>\n");
    return 1;
  }
  if(!cli_are_positions_ok(a, b)) return 1;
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

volatile int g_ctrl_c_pressed;

uint32_t g_first_scan_minimum_hold_ms = 10000;

int cli_parse_hold(const char* seconds_text, uint32_t* hold_ms) {
  char* end;
  long s = strtol(seconds_text, &end, 10);
  if(end == seconds_text || *end || !(s >= 0 && s <= 120)) {
    fprintf(stderr, "-h wants a hold of 0..120 s\n");
    return 1;
  }
  *hold_ms = (uint32_t)s * 1000;
  return 0;
}

static bool kept_inquiry_says_loader(void) {
  uint8_t inquiry_response[SC_KEPT_INQUIRY_LENGTH];
  int32_t inquiry_length = sc_copy_kept_inquiry(inquiry_response);
  return inquiry_length > 0 &&
         ft_is_loader(inquiry_response, (size_t)inquiry_length);
}

static void print_ftio_text_on_stdout(void* context, const char* text) {
  (void)context;
  fputs(text, stdout);
}

static void print_ftio_start_failure_as_ft_error(void* context,
                                                 const char* text) {
  (void)context;
  fprintf(stderr, "ft: %s", text);
}

static int cmd_park(void) { return sc_park(cli_print_message) != 0; }

static bool command_stops_on_ctrl_c(const char* cmd) {
  return strcmp(cmd, "scan") == 0 ||
         strcmp(cmd, "crop") == 0 ||
         strcmp(cmd, "park") == 0 ||
         strcmp(cmd, "goto") == 0 ||
         strcmp(cmd, "move") == 0 ||
         strcmp(cmd, "live") == 0;
}

static bool loader_needs_upload_and_it_failed(const char* cmd, int* rc) {
  return strcmp(cmd, "upload") != 0 &&
         kept_inquiry_says_loader() &&
         (*rc = cli_auto_upload()) != 0;
}

int main(int argc, char** argv) {
  const char* cmd;
  int rc = 0, i, k;

  if(argc >= 2 && strcmp(argv[1], "--version") == 0) {
    printf("ft %s\n", FT_VERSION);
    return 0;
  }
  for(i = k = 1; i < argc; i++)
    if(strcmp(argv[i], "--probe") == 0 && i + 1 < argc) {
      if(cli_parse_probes(argv[++i])) {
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
      cli_set_stall(stall_line, (uint32_t)ms);
    } else if(strcmp(argv[i], "--microcode") == 0) {
      if(i + 1 >= argc) {
        fprintf(stderr, "ft: --microcode needs a path\n");
        return 2;
      }
      g_microcode_path_or_null = argv[++i];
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
  cli_load_lens_from_focus_txt_or_built_in();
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
      "  --probe L[:igp],.. (scan, crop) at image line L: INQUIRY (i), GET\n"
      "                     WINDOW (g), peek drum 4000:8ed0 (p); default i\n"
      "  --stall L:ms       (scan, crop) stop reading for ms at image line "
      "L\n"
      "  --microcode PATH   the MICROCOD.3XX to upload (default: beside\n"
      "                     ft, then the current directory)\n"
      "  --device PATH      probe only this device (Linux: e.g. /dev/sg1;\n"
      "                     default: every " IO_SCANNER_DEVICE_NAME
      " whose vendor is\n"
      "                     Imacon)\n"
      "\n"
      "After a power-up the scanner answers as its loader (\"SCSI "
      "Loader\"):\n"
      "every command but inquiry and upload then uploads the microcode\n"
      "first, finds it again (it can move to another /dev/sgN) and\n"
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
  if(io_scsi_init(print_ftio_start_failure_as_ft_error, NULL) != 0) return 1;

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
    if(command_stops_on_ctrl_c(cmd)) {
      if(io_catch_ctrl_c(&g_ctrl_c_pressed) != 0) {
        fprintf(stderr, "ft: cannot catch Ctrl+C\n");
        return 1;
      }
    }

    if(0) {
    } else if(loader_needs_upload_and_it_failed(cmd, &rc)) {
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
      rc = io_reset_bus_if_scanner_alone(print_ftio_text_on_stdout, NULL) == 0
             ? 0
             : 1;
    } else if(strcmp(cmd, "scanstop") == 0) {
      rc = cli_cmd_scanstop();
    } else if(strcmp(cmd, "stop") == 0) {
      rc = cli_cmd_stop_as_flexcolor_ends_a_preview_twice_without_parking();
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
      rc = cli_cmd_upload(argc > 2 ? argv[2] : g_microcode_path_or_null);
    } else {
      fprintf(stderr,
              "ft: unknown command '%s' (try without args "
              "for usage)\n",
              cmd);
      rc = 2;
    }
  }

  if(g_io_open_scanner_or_none != IO_NO_SCANNER)
    io_close_scanner(g_io_open_scanner_or_none);
  return rc;
}
