/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Print modules (ft_print.h): the science behind the emulsions. One file
 * per module (ft_pm_*.c); an emulsion (ft_emulsion.c) picks one per slot
 * and gives it its parameters. To add science: a new module file with its
 * parameter block here, then an emulsion entry that uses it. Every module
 * is pure C99 (libft/test/purity.sh). */
#ifndef FT_PM_H
#define FT_PM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_print.h"

/* Film: classic = the frame's own auto range (ft_estimate_recipe:
 * contrast stretched per frame, today's ftdev export); stock = one range
 * for the roll, scale x ratio (no per-frame stretch). */
extern const ft_film_module ft_film_module_classic;
extern const ft_film_module ft_film_module_stock;

/* The stock film module's parameters. */
typedef struct ft_stock_film_parameters {
  /* the green range, D: the emulsion's contrast */
  float scale_density;
  /* ratio is given; else the roll's median r/g and b/g ratio */
  bool has_ratio;
  /* range[c] / range[green]; green = 1 */
  float ratio[3];
} ft_stock_film_parameters;

/* Balance: classic = ft_estimate_recipe's exposure (highlight at paper
 * white), no tint; frontier = large-area density with correction slopes
 * below 1 (ft_pm_frontier.c). */
extern const ft_balance_module ft_balance_module_classic;
extern const ft_balance_module ft_balance_module_frontier;

/* The frontier balance's parameters. */
typedef struct ft_frontier_parameters {
  /* the density e the frame's mean film density prints at */
  double aim_density;
  /* density: the share of a frame's deviation from the roll that is
   * corrected */
  double density_correction;
  /* colour: the same for colour, < 1 */
  double colour_correction;
  /* colour: the largest per-frame correction, D */
  double clamp_density;
  /* blocks this saturated (max |d_c - mean|, D) are left out of the
   * means */
  double saturation_limit;
  /* the colour reference for short rolls */
  double aim_colour[3];
  /* with fewer frames: aim_colour, not the roll median */
  uint32_t min_frames;
} ft_frontier_parameters;

/* Print: classic = ft_render's sigmoid paper; lut3d = a 3D table on the
 * filtered density e (ft_pm_lut3d.c). */
extern const ft_print_module ft_print_module_classic;
extern const ft_print_module ft_print_module_lut3d;

/* The classic paper's parameters: the recipe's grade, paper_black and
 * paper_white. NULL parameters: ft_init_recipe's. */
typedef struct ft_paper_parameters {
  float grade;
  float black;
  float white;
} ft_paper_parameters;

/* The lut3d print's parameters. */
typedef struct ft_lut3d_parameters {
  const ft_cube* cube;
  /* the density e at cube coordinate 0 and 1 */
  float low_density;
  float high_density;
} ft_lut3d_parameters;

/* Print: finish = a paper of its own (per-channel contrast, shadow and
 * highlight hardness, Dmax, base white) and a colour stage (chroma and
 * hue per hue band, shadow and highlight tints, a b&w paper tone) in
 * OKLab, baked into a cube when the print compiles (ft_pm_finish.c). */
extern const ft_print_module ft_print_module_finish;

/* the hue bands a finish works on, at these OKLab hue angles (degrees):
 * red 25, skin 55, yellow 100, green 140, cyan 200, sky 240, blue 265,
 * purple 320 */
#define FT_FINISH_BANDS 8

/* One hue band's change. */
typedef struct ft_finish_band {
  /* chroma multiplier, 1 = unchanged */
  float chroma;
  /* hue shift, degrees; + = counter-clockwise (red -> yellow -> green) */
  float hue_degrees;
} ft_finish_band;

/* A tint pushed into the shadows or the highlights. */
typedef struct ft_finish_tint {
  /* the OKLab hue it pushes towards, degrees */
  float hue_degrees;
  /* how far, OKLab chroma units at full weight; 0 = none */
  float amount;
} ft_finish_tint;

/* The finish print's parameters. */
typedef struct ft_finish_parameters {
  /* paper contrast: x the recipe's grade, 1 = the classic paper */
  float contrast;
  /* per-channel contrast (crossover): x contrast, 1 1 1 = none */
  float channel_contrast[3];
  /* how hard the paper runs into its black (shadows) and its white
   * (highlights): 1 = the classic symmetric sigmoid */
  float shadow_hardness;
  float highlight_hardness;
  /* the paper's black and base white, D (the recipe's paper_black and
   * paper_white) */
  float paper_black;
  float paper_white;
  /* a cast: per channel, a shift of the print position in fractions of
   * the roll's range (slides: D); + = that channel prints lighter, so
   * 0.02 0 -0.02 is warm; 0 0 0 = none */
  float cast[3];
  /* colour: chroma x for every hue, then per band */
  float saturation;
  ft_finish_band bands[FT_FINISH_BANDS];
  /* split tints, applied before the bands */
  ft_finish_tint shadow_tint;
  ft_finish_tint highlight_tint;
  /* b&w: the paper's tone (warm, cold, selenium), strongest in the
   * shadows */
  ft_finish_tint paper_tone;
} ft_finish_parameters;

/* The guard: a print keeps every colour at x 0.55 .. 1.55 the chroma
 * it had and turns its hue no more than 12 degrees (skin, OKLab hue 40
 * .. 70: 7), measured on a ring of hues (OKLab chroma 0.09, lightness
 * 0.4 0.6 0.8). The limits the looks were measured against: no finish
 * blows a colour out. */
#define FT_FINISH_MIN_CHROMA 0.55
#define FT_FINISH_MAX_CHROMA 1.55
#define FT_FINISH_MAX_TURN 12.0
#define FT_FINISH_MAX_SKIN_TURN 7.0

/* The finish kept to the guard: the hue turns and the tints scaled back
 * as far as needed, then the chroma changes (in log terms); a finish
 * inside the limits comes out as it went in. finish compiles every print
 * through it. */
void ft_guard_finish(const ft_finish_parameters* finish, ft_render_mode mode,
                     ft_finish_parameters* out);

/* A finish that changes nothing: the classic paper, no colour stage. */
extern const ft_finish_parameters ft_finish_neutral;

/* Apply finish's compiled form (ft_apply_print). */
void ft_apply_finish(const ft_print_finish* finish, const float* input,
                     float* output, size_t pixel_count);

/* The colour stage on one linear Rec.2020 colour, in double: what the
 * cube's nodes hold (tests hold the cube to it). */
void ft_apply_finish_colour(const ft_finish_parameters* finish,
                            ft_render_mode mode, const double input[3],
                            double output[3]);

/* Tetrahedral interpolation in cube at position (0..size-1 per axis,
 * red, green, blue), shared by lut3d and finish. */
void ft_interpolate_cube(const ft_cube* cube, const float position[3],
                         float out[3]);

/* Output: classic = the recipe's matrix (parameters: 9 floats, NULL =
 * the default sRGB primaries -> Rec.2020). */
extern const ft_output_module ft_output_module_classic;

/* Apply lut3d's compiled form (ft_apply_print). */
void ft_apply_lut3d(const ft_print_lut* lut, const float* input, float* output,
                    size_t pixel_count);

/* The median of values[0..count) (count >= 1); sorts values. */
double ft_get_print_median(double* values, uint32_t count);

#endif
