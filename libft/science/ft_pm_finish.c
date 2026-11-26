/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The finish print module (ft_pm.h): how a darkroom paper or a lab
 * prints the film.
 *
 * Paper: the classic sigmoid paper (ft_render.c) with a contrast of its
 * own per channel (unequal contrasts give the crossover: cool shadows,
 * warm highlights) and its own hardness at either end. It lives in the
 * render's per-channel input tables, so it costs nothing per pixel.
 *
 * Colour: in OKLab, where lightness, chroma and hue are separate. Split
 * tints first (a hue pushed into the shadows or the highlights), then
 * eight hue bands that each scale chroma and turn hue, with smooth
 * overlaps. This stage is 3D, so it is baked into a cube when the print
 * compiles (in the browser, never stored) and applied by tetrahedral
 * interpolation on the render's linear Rec.2020 output.
 *
 * Pure C99: no I/O, no allocation. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_pm.h"

#define GREEN 1
#define PI 3.14159265358979323846

/* the bands' centres, OKLab hue in degrees: red, skin, yellow, green,
 * cyan, sky, blue, purple */
static const double BAND_HUE_DEGREES[FT_FINISH_BANDS] = {25,  55,  100, 140,
                                                         200, 240, 265, 320};
/* how far a band reaches: the width (standard deviation) of its bell
 * curve over hue, degrees; neighbours overlap smoothly */
#define BAND_WIDTH_DEGREES 28.0
/* below this OKLab chroma a colour is close to grey: the bands fade out
 * towards it, because grey has no meaningful hue */
#define BAND_CHROMA_FADE 0.04

/* split tints: the shadow tint is full at L 0.20 and gone at L 0.55; the
 * highlight tint starts at L 0.60 and is full at L 0.95 */
#define SHADOW_TINT_TOP 0.55
#define HIGHLIGHT_TINT_BOTTOM 0.60
#define TINT_SPAN 0.35
/* the tints' fade curve: weight = ramp^1.5 (soft start) */
#define TINT_CURVE 1.5

/* slides: mid grey, around which a finish's contrast turns */
#define SLIDE_MID_GREY 0.18

/* linear Rec.2020 -> OKLab's cone response (the OKLab M1 matrix times
 * Rec.2020 -> XYZ, D65), its inverse, and OKLab's M2 and its inverse */
static const double REC2020_TO_LMS[9] = {
  0.6166884418, 0.3601590705, 0.0230432935, 0.2651401962, 0.6358564847,
  0.0990302336, 0.1001506451, 0.2040043234, 0.6963246774};
static const double LMS_TO_REC2020[9] = {
  2.1401404110,  -1.2463559505, 0.1064317259,  -0.8848324528, 2.1631727207,
  -0.2783615921, -0.0485790580, -0.4544909080, 1.5023562946};
static const double LMS_TO_LAB[9] = {
  0.2104542553, 0.7936177850, -0.0040720468, 1.9779984951, -2.4285922050,
  0.4505937099, 0.0259040371, 0.7827717662,  -0.8086757660};
static const double LAB_TO_LMS[9] = {
  0.9999999985,  0.3963377922, 0.2158037581,  1.0000000089, -0.1055613423,
  -0.0638541748, 1.0000000547, -0.0894841821, -1.2914855379};

const ft_finish_parameters ft_finish_neutral = {
  .contrast = 1,
  .channel_contrast = {1, 1, 1},
  .shadow_hardness = 1,
  .highlight_hardness = 1,
  .paper_black = 2.0f,
  .paper_white = 0,
  .saturation = 1,
  .bands = {{1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}, {1, 0}}};

static const ft_finish_parameters* get_finish(const void* parameters) {
  if(parameters == NULL) return &ft_finish_neutral;
  return parameters;
}

static void multiply(const double matrix[9], const double in[3],
                     double out[3]) {
  for(uint32_t row = 0; row < 3; row++) {
    out[row] = matrix[3 * row] * in[0] +
               matrix[3 * row + 1] * in[1] +
               matrix[3 * row + 2] * in[2];
  }
}

static double clamp(double value, double low, double high) {
  if(!(value > low)) return low;
  if(value > high) return high;
  return value;
}

/* the smallest angle from a to b, degrees, -180..180 */
static double get_hue_difference(double a, double b) {
  double difference = fmod(b - a + 540.0, 360.0) - 180.0;
  return difference;
}

/* Does this finish change colour at all? (else the cube is skipped) */
static bool has_colour_stage(const ft_finish_parameters* finish,
                             ft_render_mode mode) {
  if(mode == FT_RENDER_BW) return finish->paper_tone.amount != 0;
  if(finish->saturation != 1) return true;
  if(finish->shadow_tint.amount != 0) return true;
  if(finish->highlight_tint.amount != 0) return true;
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    if(finish->bands[band].chroma != 1) return true;
    if(finish->bands[band].hue_degrees != 0) return true;
  }
  return false;
}

/* OKLab -> linear Rec.2020 */
static void lab_to_rec2020(const double lab[3], double rgb[3]) {
  double lms[3];
  multiply(LAB_TO_LMS, lab, lms);
  /* undo the cube root */
  for(uint32_t k = 0; k < 3; k++) lms[k] = lms[k] * lms[k] * lms[k];
  multiply(LMS_TO_REC2020, lms, rgb);
}

/* push a, b towards a tint's hue by weight x the tint's amount */
static void add_tint(const ft_finish_tint* tint, double weight, double* a,
                     double* b) {
  double radians = tint->hue_degrees * PI / 180;
  *a += weight * tint->amount * cos(radians);
  *b += weight * tint->amount * sin(radians);
}

void ft_apply_finish_colour(const ft_finish_parameters* finish,
                            ft_render_mode mode, const double input[3],
                            double output[3]) {
  double lms[3];
  double lab[3];
  multiply(REC2020_TO_LMS, input, lms);
  /* OKLab works on the cube root of the cone response */
  for(uint32_t k = 0; k < 3; k++) lms[k] = cbrt(lms[k]);
  multiply(LMS_TO_LAB, lms, lab);
  double lightness = lab[0];
  double a = lab[1];
  double b = lab[2];

  if(mode == FT_RENDER_BW) {
    /* grey in, the paper's tone added, strongest in the shadows. Added as
     * a difference (toned minus untoned at the same lightness): OKLab's
     * grey and Rec.2020's differ by ~1e-4, and a b&w print with no tone
     * must stay exactly grey. */
    double toned[3] = {lightness, 0, 0};
    double plain[3] = {lightness, 0, 0};
    double toned_rgb[3];
    double plain_rgb[3];
    add_tint(&finish->paper_tone, clamp(1 - lightness, 0, 1), &toned[1],
             &toned[2]);
    lab_to_rec2020(toned, toned_rgb);
    lab_to_rec2020(plain, plain_rgb);
    for(uint32_t k = 0; k < 3; k++) {
      output[k] = input[k] + toned_rgb[k] - plain_rgb[k];
    }
    return;
  }
  double shadow = clamp((SHADOW_TINT_TOP - lightness) / TINT_SPAN, 0, 1);
  double highlight =
    clamp((lightness - HIGHLIGHT_TINT_BOTTOM) / TINT_SPAN, 0, 1);
  add_tint(&finish->shadow_tint, pow(shadow, TINT_CURVE), &a, &b);
  add_tint(&finish->highlight_tint, pow(highlight, TINT_CURVE), &a, &b);

  /* sqrt rather than hypot: the browser build's allowed libm calls
   * (test/purity.sh); OKLab values are small, nothing overflows */
  double chroma = sqrt(a * a + b * b);
  double hue = atan2(b, a) * 180 / PI;
  double scale = finish->saturation;
  double turn = 0;
  /* grey has no hue: the bands fade in with chroma */
  double colourful = clamp(chroma / BAND_CHROMA_FADE, 0, 1);
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    double distance = get_hue_difference(BAND_HUE_DEGREES[band], hue);
    double reach = distance / BAND_WIDTH_DEGREES;
    double weight = exp(-0.5 * reach * reach) * colourful;
    scale *= 1 + (finish->bands[band].chroma - 1) * weight;
    turn += finish->bands[band].hue_degrees * weight;
  }
  chroma *= scale;
  double radians = (hue + turn) * PI / 180;
  a = chroma * cos(radians);
  b = chroma * sin(radians);

  lab[0] = lightness;
  lab[1] = a;
  lab[2] = b;
  lab_to_rec2020(lab, output);
}

/* One channel of the paper: the classic paper's sigmoid with the
 * finish's contrast for this channel and its hardness at each end;
 * slides: the finish's contrast as a gamma around mid grey. */
static double print_on_paper(const ft_recipe* recipe,
                             const ft_finish_parameters* finish,
                             uint32_t channel, double transmittance) {
  if(!(transmittance >= FT_TRANSMITTANCE_FLOOR)) {
    transmittance = FT_TRANSMITTANCE_FLOOR;
  }
  if(transmittance > FT_RENDER_MAX_TRANSMITTANCE) {
    transmittance = FT_RENDER_MAX_TRANSMITTANCE;
  }
  double contrast = finish->contrast * finish->channel_contrast[channel];
  if(recipe->mode == FT_RENDER_SLIDE) {
    double black = pow(10, -recipe->base_density[channel]);
    double value =
      (transmittance - black) /
      (1 - black) *
      pow(2, recipe->exposure) *
      pow(10, recipe->tint[channel] / 100.0 + finish->cast[channel]);
    if(!(value > 0)) return 0;
    double deepest = pow(10, -(recipe->paper_black - recipe->paper_white));
    double shaped = SLIDE_MID_GREY * pow(value / SLIDE_MID_GREY, contrast);
    return clamp(shaped, deepest, 1);
  }
  double position = ft_get_print_position(recipe, channel, transmittance) -
                    finish->cast[channel];
  /* + = towards the paper's black (shadows), - = its white */
  double hardness =
    position > 0 ? finish->shadow_hardness : finish->highlight_hardness;
  double steepness = 4 * recipe->grade * contrast * hardness;
  double sigmoid = 1 / (1 + exp(-steepness * position));
  double paper_density =
    recipe->paper_white + (recipe->paper_black - recipe->paper_white) * sigmoid;
  return pow(10, -(paper_density - recipe->paper_white));
}

/* the guard's test colours: a ring of OKLab hues at this chroma, at
 * these lightnesses (shadow, mid, light) */
#define GUARD_CHROMA 0.09
#define GUARD_HUE_STEP_DEGREES 5
static const double GUARD_LIGHTNESS[3] = {0.4, 0.6, 0.8};
/* skin: these OKLab hues */
#define SKIN_LOW_DEGREES 40
#define SKIN_HIGH_DEGREES 70
/* the guard's search: halvings of the scale */
#define GUARD_STEPS 12

/* the change at strength k (0 = none, 1 = all): chroma k in log terms,
 * or hue turns and tints k */
static void scale_finish(const ft_finish_parameters* in, double chroma_k,
                         double turn_k, ft_finish_parameters* out) {
  *out = *in;
  out->saturation = (float)pow(in->saturation, chroma_k);
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    out->bands[band].chroma = (float)pow(in->bands[band].chroma, chroma_k);
    out->bands[band].hue_degrees =
      (float)(in->bands[band].hue_degrees * turn_k);
  }
  out->shadow_tint.amount = (float)(in->shadow_tint.amount * turn_k);
  out->highlight_tint.amount = (float)(in->highlight_tint.amount * turn_k);
}

/* Does the colour stage keep to the limits on the ring? chroma: the
 * chroma limits, else the hue limits */
static bool keeps_limits(const ft_finish_parameters* finish, bool chroma) {
  for(uint32_t level = 0; level < 3; level++) {
    for(int32_t hue = 0; hue < 360; hue += GUARD_HUE_STEP_DEGREES) {
      double radians = hue * PI / 180;
      double lab[3] = {GUARD_LIGHTNESS[level], GUARD_CHROMA * cos(radians),
                       GUARD_CHROMA * sin(radians)};
      double rgb[3];
      double out[3];
      double lms[3];
      lab_to_rec2020(lab, rgb);
      ft_apply_finish_colour(finish, FT_RENDER_NEGATIVE, rgb, out);
      multiply(REC2020_TO_LMS, out, lms);
      for(uint32_t k = 0; k < 3; k++) lms[k] = cbrt(lms[k]);
      multiply(LMS_TO_LAB, lms, lab);
      if(chroma) {
        double ratio = sqrt(lab[1] * lab[1] + lab[2] * lab[2]) / GUARD_CHROMA;
        if(ratio < FT_FINISH_MIN_CHROMA || ratio > FT_FINISH_MAX_CHROMA) {
          return false;
        }
        continue;
      }
      double turn =
        fabs(get_hue_difference(hue, atan2(lab[2], lab[1]) * 180 / PI));
      bool is_skin = hue >= SKIN_LOW_DEGREES && hue <= SKIN_HIGH_DEGREES;
      if(turn > (is_skin ? FT_FINISH_MAX_SKIN_TURN : FT_FINISH_MAX_TURN)) {
        return false;
      }
    }
  }
  return true;
}

/* the largest strength in 0..1 that keeps the limits (0 always does) */
static double find_strength(const ft_finish_parameters* finish, bool chroma,
                            double turn_k) {
  ft_finish_parameters scaled;
  scale_finish(finish, chroma ? 1 : 0, chroma ? turn_k : 1, &scaled);
  if(keeps_limits(&scaled, chroma)) return 1;
  double low = 0;
  double high = 1;
  for(uint32_t step = 0; step < GUARD_STEPS; step++) {
    double middle = (low + high) / 2;
    scale_finish(finish, chroma ? middle : 0, chroma ? turn_k : middle,
                 &scaled);
    if(keeps_limits(&scaled, chroma)) {
      low = middle;
    } else {
      high = middle;
    }
  }
  return low;
}

void ft_guard_finish(const ft_finish_parameters* finish, ft_render_mode mode,
                     ft_finish_parameters* out) {
  *out = *finish;
  /* b&w has no colour but the paper's tone */
  if(mode == FT_RENDER_BW || has_colour_stage(finish, mode) == false) return;
  /* the hue first (turns and tints), then the chroma with that hue */
  double turn_k = find_strength(finish, false, 1);
  double chroma_k = find_strength(finish, true, turn_k);
  scale_finish(finish, chroma_k, turn_k, out);
}

static void set_finish_recipe(const void* parameters, ft_recipe* recipe) {
  const ft_finish_parameters* finish = get_finish(parameters);
  recipe->paper_black = finish->paper_black;
  recipe->paper_white = finish->paper_white;
}

static int32_t compile_finish(const void* parameters, const ft_recipe* recipe,
                              ft_print_render* render, ft_err* error) {
  ft_finish_parameters guarded;
  ft_guard_finish(get_finish(parameters), recipe->mode, &guarded);
  const ft_finish_parameters* finish = &guarded;
  ft_print_finish* compiled = &render->compiled.finish;
  /* validation, the matrix and the curves come from the render core;
   * the input tables from this finish's paper */
  if(ft_validate_recipe(recipe, error) != 0) return -1;
  ft_compile_render_output(recipe, &compiled->render);
  render->kind = FT_PRINT_KIND_FINISH;
  bool is_bw = recipe->mode == FT_RENDER_BW;
  for(uint32_t channel = 0; channel < 3; channel++) {
    /* b&w: apply reads only the green table */
    if(is_bw && channel != GREEN) continue;
    for(uint32_t index = 0; index < FT_RENDER_INPUT_SIZE; index++) {
      compiled->render.input[channel][index] = (float)print_on_paper(
        recipe, finish, channel, ft_get_render_input_node(index));
    }
  }

  compiled->has_colour = has_colour_stage(finish, recipe->mode);
  compiled->cube.size = FT_FINISH_CUBE_SIZE;
  compiled->cube.nodes = compiled->nodes;
  if(compiled->has_colour == false) return 0;
  const uint32_t size = FT_FINISH_CUBE_SIZE;
  for(uint32_t blue = 0; blue < size; blue++) {
    for(uint32_t green = 0; green < size; green++) {
      for(uint32_t red = 0; red < size; red++) {
        /* node coordinates are sqrt(value): finer steps in the
         * shadows, where the eye sees them */
        double coordinate[3] = {(double)red / (size - 1),
                                (double)green / (size - 1),
                                (double)blue / (size - 1)};
        double linear[3];
        double coloured[3];
        for(uint32_t k = 0; k < 3; k++) {
          linear[k] = coordinate[k] * coordinate[k];
        }
        ft_apply_finish_colour(finish, recipe->mode, linear, coloured);
        /* red index fastest, as ft_interpolate_cube reads */
        float* node =
          compiled->nodes + 3 * ((blue * size + green) * size + red);
        for(uint32_t k = 0; k < 3; k++) node[k] = (float)coloured[k];
      }
    }
  }
  return 0;
}

/* Tetrahedral interpolation at position (0..size-1 per axis): the cube
 * cell is split into six tetrahedra by the order of the fractions, and
 * the value is a weighted sum along the edges of the one that holds the
 * point. */
void ft_interpolate_cube(const ft_cube* cube, const float position[3],
                         float out[3]) {
  int32_t size = cube->size;
  int32_t corner[3];
  float fraction[3];
  for(uint32_t axis = 0; axis < 3; axis++) {
    corner[axis] = (int32_t)position[axis];
    if(corner[axis] > size - 2) corner[axis] = size - 2;
    fraction[axis] = position[axis] - (float)corner[axis];
  }
  /* the node at corner + (red, green, blue), red index fastest */
#define NODE(red, green, blue)                                               \
  (cube->nodes +                                                             \
   3 * (((size_t)(corner[2] + (blue)) * size + corner[1] + (green)) * size + \
        corner[0] +                                                          \
        (red)))
  const float* c000 = NODE(0, 0, 0);
  const float* c100 = NODE(1, 0, 0);
  const float* c010 = NODE(0, 1, 0);
  const float* c001 = NODE(0, 0, 1);
  const float* c110 = NODE(1, 1, 0);
  const float* c101 = NODE(1, 0, 1);
  const float* c011 = NODE(0, 1, 1);
  const float* c111 = NODE(1, 1, 1);
#undef NODE
  float r = fraction[0];
  float g = fraction[1];
  float b = fraction[2];
  for(uint32_t channel = 0; channel < 3; channel++) {
    uint32_t k = channel;
    if(r >= g) {
      if(g >= b) {
        out[k] = c000[k] +
                 r * (c100[k] - c000[k]) +
                 g * (c110[k] - c100[k]) +
                 b * (c111[k] - c110[k]);
      } else if(r >= b) {
        out[k] = c000[k] +
                 r * (c100[k] - c000[k]) +
                 b * (c101[k] - c100[k]) +
                 g * (c111[k] - c101[k]);
      } else {
        out[k] = c000[k] +
                 b * (c001[k] - c000[k]) +
                 r * (c101[k] - c001[k]) +
                 g * (c111[k] - c101[k]);
      }
    } else {
      if(b > g) {
        out[k] = c000[k] +
                 b * (c001[k] - c000[k]) +
                 g * (c011[k] - c001[k]) +
                 r * (c111[k] - c011[k]);
      } else if(b > r) {
        out[k] = c000[k] +
                 g * (c010[k] - c000[k]) +
                 b * (c011[k] - c010[k]) +
                 r * (c111[k] - c011[k]);
      } else {
        out[k] = c000[k] +
                 g * (c010[k] - c000[k]) +
                 r * (c110[k] - c010[k]) +
                 b * (c111[k] - c110[k]);
      }
    }
  }
}

void ft_apply_finish(const ft_print_finish* finish, const float* input,
                     float* output, size_t pixel_count) {
  ft_apply_render(&finish->render, input, output, pixel_count);
  if(finish->has_colour == false) return;
  const float top = (float)(FT_FINISH_CUBE_SIZE - 1);
  for(size_t pixel = 0; pixel < pixel_count; pixel++) {
    float* colour = output + 3 * pixel;
    float position[3];
    for(uint32_t k = 0; k < 3; k++) {
      float value = colour[k];
      if(!(value > 0)) value = 0;
      if(value > 1) value = 1;
      position[k] = sqrtf(value) * top;
    }
    float coloured[3];
    ft_interpolate_cube(&finish->cube, position, coloured);
    for(uint32_t k = 0; k < 3; k++) {
      float value = coloured[k];
      if(!(value > 0)) value = 0;
      if(value > 1) value = 1;
      colour[k] = value;
    }
  }
}

const ft_print_module ft_print_module_finish = {
  .name = "finish", .set_recipe = set_finish_recipe, .compile = compile_finish};
