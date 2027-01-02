/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test/synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ft_geom.h"

#define PI 3.14159265358979323846
#define FAINT_MIN_DENSITY 0.01
#define FAINT_DEFAULT_DENSITY_RANGE 0.08

void synth_default(synth_spec* s, ft_film film) {
  memset(s, 0, sizeof *s);
  s->px = 666;
  s->lines = 4795;
  s->y_mm_per_line = 25.4 / 525;
  s->x_mm_per_px = 25.4 * 12 / 6300;
  s->film = film;
  s->film_along_start_mm = 3.0;
  s->film_along_end_mm = 231.5;
  s->film_across_start_mm = -1.4;
  s->film_across_end_mm = 33.6;
  s->image_across_start_mm = 4.1;
  s->image_across_end_mm = 28.1;
  s->seed = 1;
  if(film == FT_FILM_SLIDE) {
    s->base_transmittance[0] = s->base_transmittance[1] =
      s->base_transmittance[2] = 0.003f;
  } else {
    s->base_transmittance[0] = 0.62f;
    s->base_transmittance[1] = 0.40f;
    s->base_transmittance[2] = 0.25f;
  }
}

void synth_add(synth_spec* s, double y0, double len, int blank) {
  s->fr[s->nframes].y0 = y0;
  s->fr[s->nframes].len = len;
  s->fr[s->nframes].blank = blank;
  s->nframes++;
}

static int in_hole(const synth_spec* s, double x, double y_tilted) {
  double ph;
  int across =
    (x >= s->film_across_start_mm + 2.0 && x < s->film_across_start_mm + 4.8) ||
    (x >= s->film_across_end_mm - 4.8 && x < s->film_across_end_mm - 2.0);
  if(!across) return 0;
  ph = fmod(y_tilted - s->film_along_start_mm - 1.0, 4.75);
  if(ph < 0) ph += 4.75;
  return ph < 1.98;
}

static double phase(int ch, unsigned seed) { return seed * 0.37 + ch * 1.1; }

static double across_term(double x, int ch, unsigned seed) {
  return sin(x * 1.3 + phase(ch, seed));
}

static double along_term(double y, int ch, unsigned seed) {
  return cos(y * 0.7 + 2 * phase(ch, seed));
}

static double content(double across, double along, double x, double y, int ch,
                      unsigned seed) {
  double v = 0.5 +
             0.25 * across * along +
             0.25 * sin((x + y) * 2.1 + 3 * phase(ch, seed));
  return v < 0 ? 0 : v > 1 ? 1 : v;
}

static int base_like_area(const synth_spec* s, double x, double y_tilted) {
  int i;
  for(i = 0; i < s->base_like_patch_count; i++)
    if(y_tilted >= s->base_like_patches[i].y0 &&
       y_tilted < s->base_like_patches[i].y1 &&
       x >= s->base_like_patches[i].x0 &&
       x < s->base_like_patches[i].x1)
      return 1;
  return s->has_base_like_blob &&
         (x - s->blob_x) * (x - s->blob_x) +
             (y_tilted - s->blob_y) * (y_tilted - s->blob_y) <
           s->blob_r * s->blob_r;
}

static int leak_area(const synth_spec* s, double x, double y_tilted) {
  int i;
  for(i = 0; i < s->dense_light_leak_count && i < 4; i++)
    if(y_tilted >= s->dense_light_leaks[i].y0 &&
       y_tilted < s->dense_light_leaks[i].y1 &&
       x >= s->dense_light_leaks[i].x0 &&
       x < s->dense_light_leaks[i].x1)
      return 1;
  return 0;
}

static int faint_area(const synth_spec* s, double x, double y_tilted) {
  int i;
  for(i = 0; i < s->faint_area_count && i < 4; i++)
    if(y_tilted >= s->faint_areas[i].y0 &&
       y_tilted < s->faint_areas[i].y1 &&
       x >= s->faint_areas[i].x0 &&
       x < s->faint_areas[i].x1)
      return 1;
  return 0;
}

#define NOT_DRAWN_YET 0

struct synth_scene {
  synth_spec grid;
  float* value;
};

synth_scene* synth_new_scene(const synth_spec* grid) {
  size_t n = (size_t)grid->lines * grid->px * 3;
  synth_scene* scene = malloc(sizeof *scene);
  if(!scene) return NULL;
  scene->grid = *grid;
  scene->value = calloc(n, sizeof *scene->value);
  if(!scene->value) {
    free(scene);
    return NULL;
  }
  return scene;
}

void synth_free_scene(synth_scene* scene) {
  if(!scene) return;
  free(scene->value);
  free(scene);
}

int synth_is_scene_of(const synth_scene* scene, const synth_spec* s) {
  const synth_spec* g = &scene->grid;
  int is_same_tilt_centre =
    s->tilt_deg == 0 || (g->image_across_start_mm == s->image_across_start_mm &&
                         g->image_across_end_mm == s->image_across_end_mm);
  return g->film == s->film &&
         g->px == s->px &&
         g->lines >= s->lines &&
         g->y_mm_per_line == s->y_mm_per_line &&
         g->x_mm_per_px == s->x_mm_per_px &&
         g->x_mm_at_pixel_0 == s->x_mm_at_pixel_0 &&
         g->tilt_deg == s->tilt_deg &&
         g->seed == s->seed &&
         is_same_tilt_centre;
}

#define GAUSSIANS 65536

static double gaussian_from_own_lcg(unsigned* st) {
  static float drawn[GAUSSIANS];
  if(drawn[0] == 0) {
    unsigned table_state = 1;
    for(int i = 0; i < GAUSSIANS; i++) {
      double u, v;
      table_state = table_state * 1103515245u + 12345u;
      u = (((table_state >> 8) & 0xffffff) + 0.5) / 16777216.0;
      table_state = table_state * 1103515245u + 12345u;
      v = ((table_state >> 8) & 0xffffff) / 16777216.0;
      drawn[i] = (float)(sqrt(-2 * log(u)) * cos(2 * PI * v));
    }
  }
  *st = *st * 1103515245u + 12345u;
  return drawn[*st >> 16];
}

static void running_box_filter_in_place(float* p, int n, long stride,
                                        int radius, float* tmp) {
  long st = stride;
  int r = radius;
  double acc = 0;
  int i, a, b;
  for(i = 0; i < n; i++) tmp[i] = p[i * st];
  for(i = 0; i < r && i < n; i++) acc += tmp[i];
  for(i = 0; i < n; i++) {
    b = i + r;
    a = i - r - 1;
    if(b < n) acc += tmp[b];
    if(a >= 0) acc -= tmp[a];
    p[i * st] = (float)(acc / ((b < n ? b : n - 1) - (a >= 0 ? a : -1)));
  }
}

static void blur(const synth_spec* s, float* t) {
  int ry = (int)(s->box_blur_radius_mm / s->y_mm_per_line + 0.5);
  int rx = (int)(s->box_blur_radius_mm / s->x_mm_per_px + 0.5);
  int n = s->lines > s->px ? s->lines : s->px, l, c, k;
  float* tmp = malloc((size_t)n * sizeof *tmp);
  if(!tmp) return;
  for(c = 0; ry > 0 && c < s->px; c++)
    for(k = 0; k < 3; k++)
      running_box_filter_in_place(t + (size_t)c * 3 + k, s->lines,
                                  (long)s->px * 3, ry, tmp);
  for(l = 0; rx > 0 && l < s->lines; l++)
    for(k = 0; k < 3; k++)
      running_box_filter_in_place(t + (size_t)l * s->px * 3 + k, s->px, 3, rx,
                                  tmp);
  free(tmp);
}

float* synth_malloc_preview(const synth_spec* s, synth_scene* scene_or_null) {
  const float* base = s->base_transmittance;
  float* t;
  double tn = tan(s->tilt_deg * PI / 180),
         xc = 0.5 * (s->image_across_start_mm + s->image_across_end_mm);
  double sy[64], sx[64], xmax = s->x_mm_at_pixel_0 + s->px * s->x_mm_per_px;
  double period = s->lines * s->y_mm_per_line;
  unsigned rng = s->seed * 2654435761u + 1, g = s->seed * 40503u + 7;
  int l, c, k, i,
    nsp = s->open_beam_speck_count < 64 ? s->open_beam_speck_count : 64;
  double* across;
  double along[3];
  float* scene = scene_or_null ? scene_or_null->value : NULL;

  if(scene_or_null && !synth_is_scene_of(scene_or_null, s)) return NULL;
  t = malloc((size_t)s->lines * s->px * 3 * sizeof *t);
  across = malloc((size_t)s->px * 3 * sizeof *across);
  if(!t || !across) {
    free(t);
    free(across);
    return NULL;
  }
  for(c = 0; c < s->px; c++)
    for(k = 0; k < 3; k++)
      across[c * 3 + k] =
        across_term(s->x_mm_at_pixel_0 + c * s->x_mm_per_px, k, s->seed);
  for(i = 0; i < nsp; i++) {
    double x0 = s->film_across_start_mm > s->x_mm_at_pixel_0
                  ? s->film_across_start_mm
                  : s->x_mm_at_pixel_0;
    double x1 = s->film_across_end_mm < xmax ? s->film_across_end_mm : xmax;
    g = g * 1103515245u + 12345u;
    sy[i] =
      s->film_along_start_mm + (s->film_along_end_mm - s->film_along_start_mm) *
                                 ((g >> 8) & 0xffff) /
                                 65536.0;
    g = g * 1103515245u + 12345u;
    sx[i] = x0 + (x1 - x0) * ((g >> 8) & 0xffff) / 65536.0;
  }
  for(l = 0; l < s->lines; l++) {
    double y = l * s->y_mm_per_line;
    double gain = 1 + s->base_gain_sine_drift * sin(2 * PI * y / period);
    for(k = 0; k < 3; k++) along[k] = along_term(y, k, s->seed);
    for(c = 0; c < s->px; c++) {
      double x = s->x_mm_at_pixel_0 + c * s->x_mm_per_px;
      double y_tilted = y - (x - xc) * tn;
      float* p = t + ((size_t)l * s->px + c) * 3;
      int fr = -1, speck = 0, is_open_holder = 0;
      int is_holder_outside_film =
        y < s->film_along_start_mm ||
        y >= s->film_along_end_mm ||
        (s->holder_window_across_end_mm_or_0 >
           s->holder_window_across_start_mm_or_0 &&
         (x < s->holder_window_across_start_mm_or_0 ||
          x >= s->holder_window_across_end_mm_or_0));
      if(is_holder_outside_film) {
        for(k = 0; k < 3; k++) {
          double v = s->is_holder_open_outside_film ? 1.0
                     : s->metal_level_or_0_for_default > 0
                       ? s->metal_level_or_0_for_default
                       : 0.0005;
          if(!s->is_holder_open_outside_film && s->metal_noise_sigma > 0)
            v += s->metal_noise_sigma * gaussian_from_own_lcg(&g);
          p[k] = (float)(v < 0 ? 0 : v);
        }
        continue;
      }
      for(i = 0; i < s->open_gap_between_pieces_count && i < 4; i++)
        if(y >= s->open_gaps_between_pieces[i].y0 &&
           y < s->open_gaps_between_pieces[i].y1)
          is_open_holder = 1;
      if(is_open_holder) {
        p[0] = p[1] = p[2] = 1.0f;
        continue;
      }
      int is_open_beam =
        x < s->film_across_start_mm ||
        x >= s->film_across_end_mm ||
        in_hole(s, x, y_tilted) ||
        y < s->film_along_start_mm +
              s->diagonal_start_cut_along_mm *
                (x - s->film_across_start_mm) /
                (s->film_across_end_mm - s->film_across_start_mm);
      if(is_open_beam) {
        p[0] = p[1] = p[2] = 1.0f;
        continue;
      }
      for(i = 0; i < nsp; i++)
        if((x - sx[i]) * (x - sx[i]) + (y - sy[i]) * (y - sy[i]) <
           s->speck_radius_mm * s->speck_radius_mm)
          speck = 1;
      if(speck) {
        p[0] = p[1] = p[2] = 1.0f;
        continue;
      }
      for(i = 0; i < s->nframes; i++)
        if(y_tilted >= s->fr[i].y0 && y_tilted < s->fr[i].y0 + s->fr[i].len)
          fr = i;
      for(k = 0; k < 3; k++) {
        double v = base[k];
        if(leak_area(s, x, y_tilted))
          v = s->film == FT_FILM_NEGATIVE ? base[k] * 0.05 : 0.5;
        else if(fr >= 0 &&
                !s->fr[fr].blank &&
                x >= s->image_across_start_mm &&
                x < s->image_across_end_mm &&
                !base_like_area(s, x, y_tilted)) {
          float* known = scene ? scene + ((size_t)l * s->px + c) * 3 + k : NULL;
          int is_faint = faint_area(s, x, y_tilted);
          double f;
          if(known && !is_faint && *known != NOT_DRAWN_YET) {
            f = *known;
          } else {
            double n =
              content(across[c * 3 + k],
                      tn == 0 ? along[k] : along_term(y_tilted, k, s->seed), x,
                      y_tilted, k, s->seed);
            double range = s->faint_density_range_or_0_for_default > 0
                             ? s->faint_density_range_or_0_for_default
                             : FAINT_DEFAULT_DENSITY_RANGE;
            f = is_faint ? pow(10, -(FAINT_MIN_DENSITY + range * n))
                : s->film == FT_FILM_NEGATIVE
                  ? pow(10, -(0.3 + 0.9 * n) * (1 - 0.1 * k))
                  : 0.03 + 0.6 * n;
            if(known && !is_faint) *known = (float)f;
          }
          v = s->film == FT_FILM_NEGATIVE ? base[k] * f : f;
        }
        rng = rng * 1103515245u + 12345u;
        v *= 1 + 0.004 * (((rng >> 16) & 1023) / 511.5 - 1);
        if(s->multiplicative_grain_fraction > 0)
          v *= 1 + s->multiplicative_grain_fraction * gaussian_from_own_lcg(&g);
        v *= gain;
        p[k] = (float)(v < 0 ? 0 : v > 1 ? 1 : v);
      }
    }
  }
  free(across);
  if(s->box_blur_radius_mm > 0) blur(s, t);
  if(s->additive_noise_sigma > 0)
    for(i = 0; i < 3; i++)
      for(l = 0; l < s->lines; l++)
        for(c = 0; c < s->px; c++) {
          float* p = t + ((size_t)l * s->px + c) * 3 + i;
          double v = *p + s->additive_noise_sigma * gaussian_from_own_lcg(&g);
          *p = (float)(v < 0 ? 0 : v > 1 ? 1 : v);
        }
  return t;
}

void synth_window(const synth_win* w, synth_win_scan* s) {
  synth_spec sp;
  double scale = w->ppi * w->bin, half = (w->bin - 1) / 2.0, xm0, xm1;
  double synth_row_0_holder_mm;
  int k = 12 / w->bin, tl, l, c, i;
  float* t;

  double across_offset_mm =
    w->holder_or_null_for_offset_0 != NULL
      ? ft_get_holder_across_offset_mm(w->holder_or_null_for_offset_0)
      : 0;

  memset(s, 0, sizeof *s);
  s->first_line = (long)floor(w->along_start_mm / 25.4 * w->ppi + 0.5);
  s->first_output_pixel =
    (long)floor((ft_get_ccd_pixel_from_mm(w->across_start_mm + across_offset_mm,
                                          scale, FT_DEFAULT_CCD_CENTRE_PIXEL) -
                 FT_CCD_PIXEL_AT_WINDOW_X_0) /
                  w->bin +
                0.5);
  xm0 = ft_get_across_mm_from_ccd_pixel(
          ft_get_ccd_pixel_from_output(s->first_output_pixel, 0, w->bin) + half,
          scale, FT_DEFAULT_CCD_CENTRE_PIXEL) -
        across_offset_mm;
  xm1 = ft_get_across_mm_from_ccd_pixel(
          ft_get_ccd_pixel_from_output(s->first_output_pixel, 1, w->bin) + half,
          scale, FT_DEFAULT_CCD_CENTRE_PIXEL) -
        across_offset_mm;
  s->px = (int)(w->across_width_approximate_mm / (xm1 - xm0));
  s->lines = (int)floor(w->along_length_mm / 25.4 * w->ppi + 0.5);
  tl = s->lines - 2 * k;

  synth_default(&sp, FT_FILM_NEGATIVE);
  sp.px = s->px;
  sp.lines = tl;
  sp.y_mm_per_line = 25.4 / w->ppi;
  sp.x_mm_per_px = xm1 - xm0;
  sp.x_mm_at_pixel_0 = xm0;
  sp.film_along_start_mm = -50;
  sp.film_along_end_mm = 1000;
  sp.box_blur_radius_mm = 0.05;
  sp.multiplicative_grain_fraction = 0.02;
  sp.is_holder_open_outside_film = w->is_open_beam_without_film;
  if(w->is_open_beam_without_film)
    sp.film_along_start_mm = sp.film_along_end_mm = 2000;
  synth_row_0_holder_mm = (s->first_line + k) * 25.4 / w->ppi;
  for(i = 0; i < w->nfr; i++) {
    synth_add(&sp, w->fy0[i] - synth_row_0_holder_mm, w->flen[i], 0);
  }
  for(i = 0; i < w->base_like_patch_count && i < 4; i++) {
    sp.base_like_patches[i].y0 =
      w->base_like_patches[i].y0 - synth_row_0_holder_mm;
    sp.base_like_patches[i].y1 =
      w->base_like_patches[i].y1 - synth_row_0_holder_mm;
    sp.base_like_patches[i].x0 = w->base_like_patches[i].x0;
    sp.base_like_patches[i].x1 = w->base_like_patches[i].x1;
  }
  sp.base_like_patch_count = w->base_like_patch_count;
  memcpy(s->base_transmittance, sp.base_transmittance,
         sizeof s->base_transmittance);
  t = synth_malloc_preview(&sp, NULL);
  s->raw = malloc((size_t)s->lines * s->px * 3 * sizeof *s->raw);
  s->cal_lines =
    SYNTH_WINDOW_DARK_CALIBRATION_LINES + SYNTH_WINDOW_WHITE_CALIBRATION_LINES;
  s->cal = malloc((size_t)s->cal_lines * s->px * 3 * sizeof *s->cal);
  if(!t || !s->raw || !s->cal) {
    free(t);
    free(s->raw);
    free(s->cal);
    s->raw = s->cal = NULL;
    return;
  }
  for(l = 0; l < s->lines; l++)
    for(c = 0; c < s->px; c++)
      for(i = 0; i < 3; i++) {
        int src = l - (i == 0 ? 2 * k : i == 1 ? k : 0);
        float v;
        if(src < 0) src = 0;
        if(src >= tl) src = tl - 1;
        v = t[((size_t)src * s->px + c) * 3 + i];
        if(v > 1.2f) v = 1.2f;
        s->raw[((size_t)l * s->px + c) * 3 + i] =
          (unsigned short)(SYNTH_WINDOW_DARK_DN +
                           v * (SYNTH_WINDOW_WHITE_DN - SYNTH_WINDOW_DARK_DN) +
                           0.5f);
      }
  for(l = 0; l < s->cal_lines; l++)
    for(c = 0; c < s->px * 3; c++)
      s->cal[(size_t)l * s->px * 3 + c] =
        l < SYNTH_WINDOW_DARK_CALIBRATION_LINES ? SYNTH_WINDOW_DARK_DN
                                                : SYNTH_WINDOW_WHITE_DN;
  free(t);
}

void synth_window_free(synth_win_scan* s) {
  free(s->raw);
  free(s->cal);
  s->raw = s->cal = NULL;
}
