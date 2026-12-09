/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test/synth.h"

#define DEFAULT_PPI 1500
#define FULL_SIZE_TARGET_LONG_SIDE_PIXELS 2000
#define WINDOW_START_MM 99
#define WINDOW_LENGTH_MM 40
#define FRAME_START_MM 100
#define FRAME_LENGTH_MM 36

static int get_target_long_side_pixels_scaled_with_ppi(double ppi) {
  return (int)floor(FULL_SIZE_TARGET_LONG_SIDE_PIXELS * ppi / DEFAULT_PPI +
                    0.5);
}

static void add_bare_film_base_patch_inside_the_frame(synth_win* w) {
  w->base_like_patch_count = 1;
  w->base_like_patches[0].y0 = 105;
  w->base_like_patches[0].y1 = 110;
  w->base_like_patches[0].x0 = 10;
  w->base_like_patches[0].x1 = 14;
}

static int dump(const char* path, const void* p, size_t n) {
  FILE* f = fopen(path, "wb");
  int ok = f && fwrite(p, 1, n, f) == n;
  if(f && fclose(f)) ok = 0;
  return ok ? 0 : -1;
}

int main(int argc, char** argv) {
  synth_win w;
  synth_win_scan s;
  char path[512];
  FILE* f;
  int rc = 0;

  if(argc < 2 || argc > 3) {
    fprintf(stderr, "usage: window_dump <base> [ppi]\n");
    return 2;
  }
  memset(&w, 0, sizeof w);
  w.ppi = argc == 3 ? atoi(argv[2]) : DEFAULT_PPI;
  if(w.ppi < 100 || w.ppi > 6300) {
    fprintf(stderr, "window_dump: ppi %s: not 100..6300\n", argv[2]);
    return 2;
  }
  w.bin = 1;
  w.along_start_mm = WINDOW_START_MM;
  w.along_length_mm = WINDOW_LENGTH_MM;
  w.across_start_mm = 1.0;
  w.across_width_approximate_mm = 31;
  w.nfr = 1;
  w.fy0[0] = FRAME_START_MM;
  w.flen[0] = FRAME_LENGTH_MM;
  add_bare_film_base_patch_inside_the_frame(&w);
  synth_window(&w, &s);
  if(!s.raw) {
    fprintf(stderr, "window_dump: out of memory\n");
    return 1;
  }
  snprintf(path, sizeof path, "%s.raw", argv[1]);
  rc |= dump(path, s.raw, (size_t)s.lines * s.px * 6);
  snprintf(path, sizeof path, "%s.raw.cal", argv[1]);
  rc |= dump(path, s.cal, (size_t)s.cal_lines * s.px * 6);
  snprintf(path, sizeof path, "%s.raw.txt", argv[1]);
  f = fopen(path, "w");
  if(f) {
    fprintf(f,
            "preset=crop\nppi=%d\npx=%d\nx=%ld\nlines=%d\ny=%ld\n"
            "bin=1\nkept=%d\nfilm=negative\nholder=24x217\n"
            "target_px=%d\nevery_frame_at_strip_ppi=0\n"
            "film_base=%.4f %.4f %.4f\n"
            "scan_frame=1 full 101.000 36.000 4.100 24.000\n",
            (int)w.ppi, s.px, s.first_output_pixel, s.lines, s.first_line,
            s.lines, get_target_long_side_pixels_scaled_with_ppi(w.ppi),
            -log10(s.base_transmittance[0]), -log10(s.base_transmittance[1]),
            -log10(s.base_transmittance[2]));
    rc |= fclose(f) ? -1 : 0;
  } else {
    rc = -1;
  }
  synth_window_free(&s);
  if(rc) fprintf(stderr, "window_dump: cannot write %s*\n", argv[1]);
  return rc ? 1 : 0;
}
