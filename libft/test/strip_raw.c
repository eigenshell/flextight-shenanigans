/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Writes the image lines of a synthetic standard preview for the fake
 * scanner (ftio/test/ftio_fake.c, FTIO_FAKE_IMAGE): a 24x217 negative
 * strip with five full frames, as the scanner sends it. Each line is
 * 666 pixels of red, green, blue little-endian 16-bit counts, with the
 * CCD rows offset as ft reads them (red 2 lines late, green 1), dark
 * 300 and white 5000 like test/synth.c's window scans. No calibration
 * lines: the fake makes those itself. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ft_preview.h"
#include "test/synth.h"

/* the counts a black and an open-beam pixel read (test/synth.c) */
#define DARK_COUNTS 300
#define WHITE_COUNTS 5000
/* transmittance above this clips (as synth_window) */
#define MAX_TRANSMITTANCE 1.2f
/* the standard preview is bin 12: the CCD rows are 12 / 12 = 1 line
 * apart */
#define ROW_SPACING_LINES 1
#define FRAME_COUNT 5
#define FRAME_PITCH_MM 38.0
#define FRAME_LENGTH_MM 36.0
#define FIRST_FRAME_MM 4.0

/* The raw count of colour channel of aligned line source_line. */
static uint16_t get_count(const float* transmittance, int32_t lines,
                          int32_t pixels, int32_t source_line, int32_t pixel,
                          int32_t channel) {
  if(source_line < 0) source_line = 0;
  if(source_line >= lines) source_line = lines - 1;
  float value =
    transmittance[((size_t)source_line * pixels + pixel) * 3 + channel];
  if(value > MAX_TRANSMITTANCE) value = MAX_TRANSMITTANCE;
  return (uint16_t)(DARK_COUNTS + value * (WHITE_COUNTS - DARK_COUNTS) + 0.5f);
}

int main(int argc, char** argv) {
  if(argc < 2) {
    fprintf(stderr, "usage: strip_raw <out.raw>\n");
    return 2;
  }
  /* the preview's own axes, so the frames land where ft measures */
  ft_axes axes;
  ft_get_preview_axes(ft_find_preview("standard"), FT_PREVIEW_FIRST_PIXEL,
                      &axes);
  synth_spec spec;
  synth_default(&spec, FT_FILM_NEGATIVE);
  spec.x_mm0 = axes.first_pixel_mm;
  spec.x_mm_per_px = axes.mm_per_pixel;
  spec.y_mm_per_line = axes.mm_per_line;
  for(int32_t frame = 0; frame < FRAME_COUNT; frame++) {
    synth_add(&spec, FIRST_FRAME_MM + FRAME_PITCH_MM * frame, FRAME_LENGTH_MM,
              0);
  }
  float* transmittance = synth_preview(&spec);
  uint8_t* line = malloc((size_t)spec.px * 6);
  FILE* out = fopen(argv[1], "wb");
  int32_t result = 0;
  if(transmittance == NULL || line == NULL || out == NULL) {
    fprintf(stderr, "strip_raw: cannot write %s\n", argv[1]);
    result = 1;
  }
  for(int32_t raw_line = 0; result == 0 && raw_line < spec.lines; raw_line++) {
    for(int32_t pixel = 0; pixel < spec.px; pixel++) {
      for(int32_t channel = 0; channel < 3; channel++) {
        /* raw line l holds red of aligned line l - 2k, green of l - k
         * and blue of l (ft_align_rgb_rows undoes it) */
        int32_t source_line = raw_line - (2 - channel) * ROW_SPACING_LINES;
        uint16_t count = get_count(transmittance, spec.lines, spec.px,
                                   source_line, pixel, channel);
        size_t at = ((size_t)pixel * 3 + channel) * 2;
        /* little-endian: the low 8 bits first */
        line[at] = (uint8_t)(count & 0xff);
        line[at + 1] = (uint8_t)(count >> 8);
      }
    }
    if(fwrite(line, 1, (size_t)spec.px * 6, out) != (size_t)spec.px * 6) {
      fprintf(stderr, "strip_raw: cannot write %s\n", argv[1]);
      result = 1;
    }
  }
  if(out != NULL && fclose(out) != 0) result = 1;
  free(line);
  free(transmittance);
  return result;
}
