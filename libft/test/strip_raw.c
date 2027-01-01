/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ft_endian.h"
#include "ft_preview.h"
#include "test/synth.h"

#define DARK_COUNTS 300
#define WHITE_COUNTS 5000
#define CLIP_TRANSMITTANCE 1.2f
#define STANDARD_PREVIEW_BIN 12
#define ROW_SPACING_LINES \
  (FT_CCD_ROW_SPACING_LINES_AT_BIN_1 / STANDARD_PREVIEW_BIN)
#define FRAME_COUNT 5
#define FRAME_PITCH_MM 38.0
#define FRAME_LENGTH_MM 36.0
#define FIRST_FRAME_MM 4.0

static uint16_t get_raw_count(const float* transmittance, int32_t lines,
                              int32_t pixels, int32_t source_line,
                              int32_t pixel, int32_t channel) {
  if(source_line < 0) source_line = 0;
  if(source_line >= lines) source_line = lines - 1;
  float value =
    transmittance[((size_t)source_line * pixels + pixel) * 3 + channel];
  if(value > CLIP_TRANSMITTANCE) value = CLIP_TRANSMITTANCE;
  return (uint16_t)(DARK_COUNTS + value * (WHITE_COUNTS - DARK_COUNTS) + 0.5f);
}

static int32_t get_aligned_line_in_raw_line(int32_t raw_line, int32_t channel) {
  return raw_line - (2 - channel) * ROW_SPACING_LINES;
}

int main(int argc, char** argv) {
  if(argc < 2) {
    fprintf(stderr, "usage: strip_raw <out.raw>\n");
    return 2;
  }
  ft_axes axes;
  ft_get_preview_axes(ft_find_preview("standard"), NULL, FT_PREVIEW_FIRST_PIXEL,
                      FT_DEFAULT_CCD_CENTRE_PIXEL, &axes);
  synth_spec spec;
  synth_default(&spec, FT_FILM_NEGATIVE);
  spec.x_mm_at_pixel_0 = axes.pixel_0_centre_across_mm;
  spec.x_mm_per_px = axes.mm_per_pixel;
  spec.y_mm_per_line = axes.mm_per_line;
  for(int32_t frame = 0; frame < FRAME_COUNT; frame++) {
    synth_add(&spec, FIRST_FRAME_MM + FRAME_PITCH_MM * frame, FRAME_LENGTH_MM,
              0);
  }
  float* transmittance = synth_malloc_preview(&spec, NULL);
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
        int32_t source_line = get_aligned_line_in_raw_line(raw_line, channel);
        uint16_t count = get_raw_count(transmittance, spec.lines, spec.px,
                                       source_line, pixel, channel);
        size_t at = ((size_t)pixel * 3 + channel) * 2;
        ft_write_little_endian16(line + at, count);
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
