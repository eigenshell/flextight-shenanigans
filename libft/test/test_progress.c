/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>

#include "ft_progress.h"
#include "test/ftest.h"

/* p -> text == want */
static void check_line(const ft_progress* p, const char* want) {
  char buf[400];
  size_t n = ft_format_progress(p, buf, sizeof buf);
  CHECK(n == strlen(want) && strcmp(buf, want) == 0);
}

int main(void) {
  ft_progress p;
  char buf[400];

  /* the wire format: pinned, the web server and page read it */
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_BEGIN;
  p.kind = FT_PROGRESS_WINDOW;
  p.number = 3;
  check_line(&p, "progress begin window 3\n");
  p.kind = FT_PROGRESS_PREVIEW;
  p.number = 1;
  check_line(&p, "progress begin preview 1\n");
  p.kind = FT_PROGRESS_FRAME;
  p.number = 12;
  check_line(&p, "progress begin frame 12\n");
  p.kind = FT_PROGRESS_PASS;
  p.number = 2;
  check_line(&p, "progress begin pass 2\n");
  p.kind = FT_PROGRESS_UPLOAD;
  p.number = 1; /* the microcode, before a run */
  check_line(&p, "progress begin upload 1\n");
  p.kind = (ft_progress_kind)(FT_PROGRESS_UPLOAD + 1);
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD);
  p.type = FT_PROGRESS_UNIT;
  p.kind = FT_PROGRESS_WINDOW;
  p.number = 2;
  p.label = 5;
  check_line(&p, "progress unit window 2 5\n");
  p.type = FT_PROGRESS_LINES;
  p.step = 812;
  p.total = 1890;
  check_line(&p, "progress lines 812/1890\n");
  p.type = FT_PROGRESS_CALIBRATION;
  p.step = 50;
  p.total = 200;
  check_line(&p, "progress calibration 50/200\n");
  p.step = 201; /* past the flood */
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD);
  p.type = FT_PROGRESS_FILE;
  strcpy(p.path, "C:\\scans\\my strip\\strip_win05.raw");
  check_line(&p, "progress file C:\\scans\\my strip\\strip_win05.raw\n");
  p.type = FT_PROGRESS_END;
  p.status = FT_PROGRESS_OK;
  check_line(&p, "progress end ok\n");
  p.status = FT_PROGRESS_STOPPED;
  check_line(&p, "progress end stopped\n");
  p.status = FT_PROGRESS_FAILED;
  check_line(&p, "progress end failed\n");
  p.status = FT_PROGRESS_REFUSED;
  check_line(&p, "progress end refused\n");
  p.type = FT_PROGRESS_FOCUS;
  p.step = 3;
  p.label = 0;
  check_line(&p, "progress focus 3\n");
  p.label = 2;
  p.offset = 500; /* crop 3: frame 2, offset +500 */
  check_line(&p, "progress focus 3 frame 2 at +500\n");
  p.offset = -1250;
  check_line(&p, "progress focus 3 frame 2 at -1250\n");
  p.offset = 0;
  check_line(&p, "progress focus 3 frame 2 at +0\n");
  p.step = 0; /* crops count from 1 */
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD);
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_SHARP;
  p.offset = -500;
  p.sharpness = 0.0412;
  check_line(&p, "progress sharp -500 0.0412\n");
  p.offset = 750;
  p.sharpness = 1.5;
  check_line(&p, "progress sharp +750 1.5000\n");
  p.sharpness = -1; /* sharpness is >= 0 */
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD);
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FOCUSED;
  p.offset = 620;
  p.how = FT_PROGRESS_MEASURED;
  check_line(&p, "progress focused +620 measured\n");
  p.how = FT_PROGRESS_CHECKED;
  check_line(&p, "progress focused +620 checked\n");
  p.offset = -300;
  p.how = FT_PROGRESS_CARRIED;
  check_line(&p, "progress focused -300 carried\n");
  p.offset = 0;
  p.how = FT_PROGRESS_NONE;
  check_line(&p, "progress focused +0 none\n");

  /* a path the line cannot carry: nothing written */
  memset(&p, 0, sizeof p);
  p.type = FT_PROGRESS_FILE;
  strcpy(p.path, "a\nb");
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD &&
        buf[0] == 0);
  p.path[0] = 0;
  CHECK(ft_format_progress(&p, buf, sizeof buf) == FT_PROGRESS_BAD);
  /* truncation: the length needed, NUL-terminated */
  p.type = FT_PROGRESS_END;
  p.status = FT_PROGRESS_OK;
  CHECK(ft_format_progress(&p, buf, 5) == 16 && strcmp(buf, "prog") == 0);
  return TEST_DONE();
}
