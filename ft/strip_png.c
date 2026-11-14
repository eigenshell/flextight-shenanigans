/* SPDX-License-Identifier: GPL-2.0-or-later */
/* frames' strip.png: the preview strip as an 8-bit PNG, with each detected
 * frame's box and number drawn on it (yellow, dimmer when excluded). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "cli_internal.h"
#include "ft_geom.h"
#include "ft_png.h"

/* 3x5 digits, rows top to bottom, 3 bits each (MSB = left) */
static const unsigned char DIGITS[10][5] = {
  {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7},
  {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1},
  {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};

static void put_px(unsigned char* img, int w, int h, long x, long y,
                   unsigned char r, unsigned char g, unsigned char b) {
  size_t o;
  if(x < 0 || y < 0 || x >= w || y >= h) return;
  o = ((size_t)y * w + (size_t)x) * 3;
  img[o] = r;
  img[o + 1] = g;
  img[o + 2] = b;
}

static void draw_number(unsigned char* img, int w, int h, long x, long y,
                        int v) {
  char s[16];
  int i, r, c, k, scale = 4;
  snprintf(s, sizeof s, "%d", v);
  for(i = 0; s[i]; i++) {
    if(s[i] < '0' || s[i] > '9') continue;
    for(r = 0; r < 5; r++)
      for(c = 0; c < 3; c++)
        if(DIGITS[s[i] - '0'][r] & (4 >> c))
          for(k = 0; k < scale * scale; k++)
            put_px(img, w, h, x + (i * 4 + c) * scale + k % scale,
                   y + r * scale + k / scale, 255, 255, 0);
  }
}

/* strip horizontal: image x = preview line, image y = preview column.
 * Included frames yellow (dimmer when excluded), low confidence orange. */
int cli_write_strip_png(const char* path, const float* t, int lines, int px,
                        const ft_axes* ax, const ft_job* j) {
  unsigned char* img;
  long l, c;
  int i, k, rc;
  ft_err e;
  if(lines < 1 || px < 1) return -1;
  img = malloc((size_t)lines * px * 3);
  if(!img) {
    fprintf(stderr, "%s: out of memory\n", path);
    return -1;
  }
  for(l = 0; l < lines; l++)
    for(c = 0; c < px; c++)
      for(k = 0; k < 3; k++) {
        double v = t[((size_t)l * px + c) * 3 + k];
        v = v > 0 ? pow(v < 1 ? v : 1, 1 / 2.2) : 0;
        img[((size_t)c * lines + l) * 3 + k] = (unsigned char)(v * 255 + 0.5);
      }
  for(i = 0; i < (int)j->frame_count; i++) {
    const ft_job_frame* f = &j->frames[i];
    long x0 = ft_get_index_from_mm(f->along_start_mm, ax->first_line_mm,
                                   ax->mm_per_line, lines);
    long x1 = ft_get_index_from_mm(f->along_start_mm + f->length_mm,
                                   ax->first_line_mm, ax->mm_per_line, lines);
    long y0 = ft_get_index_from_mm(f->across_start_mm, ax->first_pixel_mm,
                                   ax->mm_per_pixel, px);
    long y1 = ft_get_index_from_mm(f->across_start_mm + f->width_mm,
                                   ax->first_pixel_mm, ax->mm_per_pixel, px);
    unsigned char r = f->is_included ? 255 : 128,
                  g = f->is_confidence_low ? 64 : 255;
    for(l = x0; l <= x1; l++) {
      put_px(img, lines, px, l, y0, r, g, 0);
      put_px(img, lines, px, l, y1, r, g, 0);
    }
    for(c = y0; c <= y1; c++) {
      put_px(img, lines, px, x0, c, r, g, 0);
      put_px(img, lines, px, x1, c, r, g, 0);
    }
    draw_number(img, lines, px, x0 + 6, y0 + 6, f->index);
  }
  rc = ft_write_png_rgb8(path, img, lines, px, &e);
  if(rc) fprintf(stderr, "%s\n", e.message);
  free(img);
  return rc;
}
