/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SYNTH_H
#define SYNTH_H
#include "ft.h"
#include "ft_holder.h"

#define SYNTH_MAX 32

typedef struct {
  int px, lines;
  double y_mm_per_line, x_mm_per_px;
  double x_mm_at_pixel_0;
  ft_film film;
  double film_along_start_mm, film_along_end_mm;
  double film_across_start_mm, film_across_end_mm;
  double image_across_start_mm, image_across_end_mm;
  double tilt_deg;
  int nframes;
  struct {
    double y0, len;
    int blank;
  } fr[SYNTH_MAX];
  int base_like_patch_count;
  struct {
    double y0, y1, x0, x1;
  } base_like_patches[4];
  int faint_area_count;
  struct {
    double y0, y1, x0, x1;
  } faint_areas[4];
  double faint_density_range_or_0_for_default;
  int has_base_like_blob;
  double blob_y, blob_x, blob_r;
  unsigned seed;
  float base_transmittance[3];
  double box_blur_radius_mm;
  double multiplicative_grain_fraction;
  double additive_noise_sigma;
  double base_gain_sine_drift;
  int open_beam_speck_count;
  double speck_radius_mm;
  int is_holder_open_outside_film;
  double metal_level_or_0_for_default, metal_noise_sigma;
  double holder_window_across_start_mm_or_0, holder_window_across_end_mm_or_0;
  double diagonal_start_cut_along_mm;
  int open_gap_between_pieces_count;
  struct {
    double y0, y1;
  } open_gaps_between_pieces[4];
  int dense_light_leak_count;
  struct {
    double y0, y1, x0, x1;
  } dense_light_leaks[4];
} synth_spec;

void synth_default(synth_spec* s, ft_film film);
void synth_add(synth_spec* s, double y0, double len, int blank);
typedef struct synth_scene synth_scene;
synth_scene* synth_new_scene(const synth_spec* grid);
int synth_is_scene_of(const synth_scene* scene, const synth_spec* s);
void synth_free_scene(synth_scene* scene);
float* synth_malloc_preview(const synth_spec* s, synth_scene* scene_or_null);

#define SYNTH_WINDOW_DARK_DN 300
#define SYNTH_WINDOW_WHITE_DN 5000
#define SYNTH_WINDOW_DARK_CALIBRATION_LINES 200
#define SYNTH_WINDOW_WHITE_CALIBRATION_LINES 50

typedef struct {
  double ppi;
  int bin;
  double along_start_mm, along_length_mm;
  double across_start_mm, across_width_approximate_mm;
  int nfr;
  double fy0[8], flen[8];
  int base_like_patch_count;
  struct {
    double y0, y1, x0, x1;
  } base_like_patches[4];
  int is_open_beam_without_film;
  const ft_holder* holder_or_null_for_offset_0;
} synth_win;

typedef struct {
  unsigned short *raw, *cal;
  int lines, px, cal_lines;
  long first_output_pixel, first_line;
  float base_transmittance[3];
} synth_win_scan;

void synth_window(const synth_win* w, synth_win_scan* s);
void synth_window_free(synth_win_scan* s);
#endif
