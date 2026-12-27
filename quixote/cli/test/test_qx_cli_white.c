/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "qx_cli_white.h"
#include "test/ftest.h"

#define PIXELS 4
#define BLACK_LINES 40
#define WHITE_LINES 30
#define SAMPLES_PER_LINE (PIXELS * 3)
#define CALIBRATION_BYTES ((BLACK_LINES + WHITE_LINES) * SAMPLES_PER_LINE * 2)
#define BLACK_DN 254
#define SAID_BYTES 512

static char slowed_header[] = "px=4\nppi=3460\nbin=1\nline_period=146\n";
static char stock_header[] = "px=4\nppi=3460\nbin=1\nline_period=2\n";

static void fill_calibration(uint8_t* bytes, uint32_t white_dn) {
  for(size_t at = 0; at < CALIBRATION_BYTES; at += 2) {
    size_t line = at / (SAMPLES_PER_LINE * 2);
    uint32_t dn = line < BLACK_LINES ? BLACK_DN : white_dn;
    bytes[at] = (uint8_t)(dn & 0xff);
    bytes[at + 1] = (uint8_t)(dn >> 8);
  }
}

static const char* said_on_stderr(ftw* engine, char* header, uint8_t* cal,
                                  size_t cal_length) {
  static char said[SAID_BYTES];
  static qx_cli_parts parts;
  memset(&parts, 0, sizeof parts);
  qx_cli_part* window = &parts.parts[QX_CLI_PART_WINDOW_CROP];
  window->header = header;
  window->cal_from_crop = 1;
  parts.parts[1].cal = cal;
  parts.parts[1].cal_length = cal_length;
  FILE* captured = tmpfile();
  int stderr_kept = dup(STDERR_FILENO);
  dup2(fileno(captured), STDERR_FILENO);
  qx_cli_white_say_if_clipped("w01@3460", engine, &parts, window);
  fflush(stderr);
  dup2(stderr_kept, STDERR_FILENO);
  close(stderr_kept);
  rewind(captured);
  said[fread(said, 1, sizeof said - 1, captured)] = 0;
  fclose(captured);
  return said;
}

static bool is_said(const char* said, const char* expected) {
  if(strcmp(said, expected) == 0) return true;
  fprintf(stderr, "said \"%s\", not \"%s\"\n", said, expected);
  return false;
}

int main(void) {
  static uint8_t cal[CALIBRATION_BYTES];
  ftw* engine = ftw_new();

  fill_calibration(cal, 15960);
  CHECK(is_said(said_on_stderr(engine, slowed_header, cal, sizeof cal),
                "qx: w01@3460: White clipped, colours may be off. "
                "Scan this frame again with Fast.\n"));
  CHECK(is_said(said_on_stderr(engine, stock_header, cal, sizeof cal), ""));
  CHECK(is_said(said_on_stderr(engine, NULL, cal, sizeof cal), ""));
  CHECK(is_said(said_on_stderr(engine, slowed_header, cal, sizeof cal - 1),
                "qx: w01@3460: white check: the .txt's px does not fit the "
                ".cal (white not checked)\n"));
  fill_calibration(cal, 15870);
  CHECK(is_said(said_on_stderr(engine, slowed_header, cal, sizeof cal), ""));

  ftw_free(engine);
  return TEST_DONE();
}
