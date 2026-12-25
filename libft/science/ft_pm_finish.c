/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "ft_pm.h"
#include "ft_print_private.h"

#define GREEN_CHANNEL 1
#define PI 3.14159265358979323846

static const double BAND_CENTRE_OKLAB_HUE_DEGREES[FT_FINISH_BANDS] = {
  [FT_FINISH_BAND_RED] = 25,     [FT_FINISH_BAND_SKIN] = 55,
  [FT_FINISH_BAND_YELLOW] = 100, [FT_FINISH_BAND_GREEN] = 140,
  [FT_FINISH_BAND_CYAN] = 200,   [FT_FINISH_BAND_SKY] = 240,
  [FT_FINISH_BAND_BLUE] = 265,   [FT_FINISH_BAND_PURPLE] = 320};
#define BAND_GAUSSIAN_SIGMA_DEGREES 28.0
#define BAND_FULL_STRENGTH_MIN_OKLAB_CHROMA 0.04

#define SHADOW_TINT_END_LIGHTNESS 0.55
#define HIGHLIGHT_TINT_START_LIGHTNESS 0.60
#define TINT_RAMP_LIGHTNESS 0.35
#define TINT_RAMP_EXPONENT 1.5

#define SLIDE_CONTRAST_PIVOT_GREY 0.18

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
  .contrast_factor = 1,
  .channel_contrast_factor = {1, 1, 1},
  .shadow_hardness_factor = 1,
  .highlight_hardness_factor = 1,
  .paper_black_density = 2.0f,
  .paper_white_density = 0,
  .saturation_factor = 1,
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

static double get_signed_hue_difference_degrees(double from_degrees,
                                                double to_degrees) {
  double difference = fmod(to_degrees - from_degrees + 540.0, 360.0) - 180.0;
  return difference;
}

static bool finish_changes_colour(const ft_finish_parameters* finish,
                                  ft_render_mode mode) {
  if(mode == FT_RENDER_BW) {
    return finish->bw_paper_tone.oklab_chroma_amount != 0;
  }
  if(finish->saturation_factor != 1) return true;
  if(finish->shadow_tint.oklab_chroma_amount != 0) return true;
  if(finish->highlight_tint.oklab_chroma_amount != 0) return true;
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    if(finish->bands[band].chroma_factor != 1) return true;
    if(finish->bands[band].hue_turn_degrees != 0) return true;
  }
  return false;
}

static void rec2020_to_lab(const double rgb[3], double lab[3]) {
  double lms[3];
  multiply(REC2020_TO_LMS, rgb, lms);
  for(uint32_t k = 0; k < 3; k++) lms[k] = cbrt(lms[k]);
  multiply(LMS_TO_LAB, lms, lab);
}

static void lab_to_rec2020(const double lab[3], double rgb[3]) {
  double lms[3];
  multiply(LAB_TO_LMS, lab, lms);
  for(uint32_t k = 0; k < 3; k++) lms[k] = lms[k] * lms[k] * lms[k];
  multiply(LMS_TO_REC2020, lms, rgb);
}

static void push_towards_tint(const ft_finish_tint* tint, double weight,
                              double* a, double* b) {
  double radians = tint->target_hue_degrees * PI / 180;
  *a += weight * tint->oklab_chroma_amount * cos(radians);
  *b += weight * tint->oklab_chroma_amount * sin(radians);
}

void ft_apply_finish_colour(const ft_finish_parameters* finish,
                            ft_render_mode mode, const double linear_rec2020[3],
                            double coloured_rec2020[3]) {
  const double* input = linear_rec2020;
  double* output = coloured_rec2020;
  double lab[3];
  rec2020_to_lab(input, lab);
  double lightness = lab[0];
  double a = lab[1];
  double b = lab[2];

  if(mode == FT_RENDER_BW) {
    double toned[3] = {lightness, 0, 0};
    double plain[3] = {lightness, 0, 0};
    double toned_rgb[3];
    double plain_rgb[3];
    push_towards_tint(&finish->bw_paper_tone, clamp(1 - lightness, 0, 1),
                      &toned[1], &toned[2]);
    lab_to_rec2020(toned, toned_rgb);
    lab_to_rec2020(plain, plain_rgb);
    for(uint32_t k = 0; k < 3; k++) {
      output[k] = input[k] + toned_rgb[k] - plain_rgb[k];
    }
    return;
  }
  double shadow =
    clamp((SHADOW_TINT_END_LIGHTNESS - lightness) / TINT_RAMP_LIGHTNESS, 0, 1);
  double highlight = clamp(
    (lightness - HIGHLIGHT_TINT_START_LIGHTNESS) / TINT_RAMP_LIGHTNESS, 0, 1);
  push_towards_tint(&finish->shadow_tint, pow(shadow, TINT_RAMP_EXPONENT), &a,
                    &b);
  push_towards_tint(&finish->highlight_tint, pow(highlight, TINT_RAMP_EXPONENT),
                    &a, &b);

  double chroma = sqrt(a * a + b * b);
  double hue = atan2(b, a) * 180 / PI;
  double scale = finish->saturation_factor;
  double turn = 0;
  double band_strength_by_chroma =
    clamp(chroma / BAND_FULL_STRENGTH_MIN_OKLAB_CHROMA, 0, 1);
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    double distance = get_signed_hue_difference_degrees(
      BAND_CENTRE_OKLAB_HUE_DEGREES[band], hue);
    double reach = distance / BAND_GAUSSIAN_SIGMA_DEGREES;
    double weight = exp(-0.5 * reach * reach) * band_strength_by_chroma;
    scale *= 1 + (finish->bands[band].chroma_factor - 1) * weight;
    turn += finish->bands[band].hue_turn_degrees * weight;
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

static double print_on_paper(const ft_recipe* recipe,
                             const ft_finish_parameters* finish,
                             uint32_t channel, double transmittance) {
  if(!(transmittance >= FT_TRANSMITTANCE_FLOOR_DENSITY_4_5)) {
    transmittance = FT_TRANSMITTANCE_FLOOR_DENSITY_4_5;
  }
  if(transmittance > FT_RENDER_MAX_TRANSMITTANCE) {
    transmittance = FT_RENDER_MAX_TRANSMITTANCE;
  }
  double contrast =
    finish->contrast_factor * finish->channel_contrast_factor[channel];
  if(recipe->mode == FT_RENDER_SLIDE) {
    double black = pow(10, -recipe->base_or_slide_black_density[channel]);
    double value = (transmittance - black) /
                   (1 - black) *
                   pow(2, recipe->print_exposure_stops) *
                   pow(10, recipe->filtration_cc[channel] / 100.0 +
                             finish->cast_shift[channel]);
    if(!(value > 0)) return 0;
    double deepest =
      pow(10, -(recipe->paper_black_density - recipe->paper_white_density));
    double shaped = SLIDE_CONTRAST_PIVOT_GREY *
                    pow(value / SLIDE_CONTRAST_PIVOT_GREY, contrast);
    return clamp(shaped, deepest, 1);
  }
  double position = ft_get_print_position(recipe, channel, transmittance) -
                    finish->cast_shift[channel];
  bool is_towards_black = position > 0;
  double hardness = is_towards_black ? finish->shadow_hardness_factor
                                     : finish->highlight_hardness_factor;
  double steepness = 4 * recipe->paper_grade * contrast * hardness;
  double sigmoid = 1 / (1 + exp(-steepness * position));
  double paper_density =
    recipe->paper_white_density +
    (recipe->paper_black_density - recipe->paper_white_density) * sigmoid;
  return pow(10, -(paper_density - recipe->paper_white_density));
}

#define GUARD_RING_OKLAB_CHROMA 0.09
#define GUARD_RING_HUE_STEP_DEGREES 5
static const double GUARD_RING_LIGHTNESSES[3] = {0.4, 0.6, 0.8};
#define SKIN_MIN_OKLAB_HUE_DEGREES 40
#define SKIN_MAX_OKLAB_HUE_DEGREES 70
#define GUARD_BISECTION_STEPS 12

static void scale_finish_colour(const ft_finish_parameters* finish,
                                double chroma_strength, double turn_strength,
                                ft_finish_parameters* scaled) {
  const ft_finish_parameters* in = finish;
  ft_finish_parameters* out = scaled;
  *out = *in;
  out->saturation_factor = (float)pow(in->saturation_factor, chroma_strength);
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    out->bands[band].chroma_factor =
      (float)pow(in->bands[band].chroma_factor, chroma_strength);
    out->bands[band].hue_turn_degrees =
      (float)(in->bands[band].hue_turn_degrees * turn_strength);
  }
  out->shadow_tint.oklab_chroma_amount =
    (float)(in->shadow_tint.oklab_chroma_amount * turn_strength);
  out->highlight_tint.oklab_chroma_amount =
    (float)(in->highlight_tint.oklab_chroma_amount * turn_strength);
}

static bool keeps_limits(const ft_finish_parameters* finish,
                         bool is_checking_chroma) {
  for(uint32_t level = 0; level < 3; level++) {
    for(int32_t hue = 0; hue < 360; hue += GUARD_RING_HUE_STEP_DEGREES) {
      double radians = hue * PI / 180;
      double lab[3] = {GUARD_RING_LIGHTNESSES[level],
                       GUARD_RING_OKLAB_CHROMA * cos(radians),
                       GUARD_RING_OKLAB_CHROMA * sin(radians)};
      double rgb[3];
      double out[3];
      lab_to_rec2020(lab, rgb);
      ft_apply_finish_colour(finish, FT_RENDER_NEGATIVE, rgb, out);
      rec2020_to_lab(out, lab);
      if(is_checking_chroma) {
        double ratio =
          sqrt(lab[1] * lab[1] + lab[2] * lab[2]) / GUARD_RING_OKLAB_CHROMA;
        if(ratio < FT_FINISH_MIN_CHROMA_RATIO ||
           ratio > FT_FINISH_MAX_CHROMA_RATIO) {
          return false;
        }
        continue;
      }
      double turn = fabs(get_signed_hue_difference_degrees(
        hue, atan2(lab[2], lab[1]) * 180 / PI));
      bool is_skin =
        hue >= SKIN_MIN_OKLAB_HUE_DEGREES && hue <= SKIN_MAX_OKLAB_HUE_DEGREES;
      double max_turn = is_skin ? FT_FINISH_MAX_SKIN_HUE_TURN_DEGREES
                                : FT_FINISH_MAX_HUE_TURN_DEGREES;
      if(turn > max_turn) return false;
    }
  }
  return true;
}

static double find_largest_safe_strength(const ft_finish_parameters* finish,
                                         bool is_checking_chroma,
                                         double turn_strength) {
  ft_finish_parameters scaled;
  scale_finish_colour(finish, is_checking_chroma ? 1 : 0,
                      is_checking_chroma ? turn_strength : 1, &scaled);
  if(keeps_limits(&scaled, is_checking_chroma)) return 1;
  double low = 0;
  double high = 1;
  for(uint32_t step = 0; step < GUARD_BISECTION_STEPS; step++) {
    double middle = (low + high) / 2;
    scale_finish_colour(finish, is_checking_chroma ? middle : 0,
                        is_checking_chroma ? turn_strength : middle, &scaled);
    if(keeps_limits(&scaled, is_checking_chroma)) {
      low = middle;
    } else {
      high = middle;
    }
  }
  return low;
}

void ft_guard_finish(const ft_finish_parameters* finish, ft_render_mode mode,
                     ft_finish_parameters* guarded) {
  *guarded = *finish;
  if(mode == FT_RENDER_BW || finish_changes_colour(finish, mode) == false) {
    return;
  }
  double turn_strength = find_largest_safe_strength(finish, false, 1);
  double chroma_strength =
    find_largest_safe_strength(finish, true, turn_strength);
  scale_finish_colour(finish, chroma_strength, turn_strength, guarded);
}

static void set_finish_recipe_paper(const void* parameters, ft_recipe* recipe) {
  const ft_finish_parameters* finish = get_finish(parameters);
  recipe->paper_black_density = finish->paper_black_density;
  recipe->paper_white_density = finish->paper_white_density;
}

static void open_colour_cube(ft_print_finish* finish) {
  finish->has_colour_stage = true;
  finish->cube.nodes_per_axis = FT_FINISH_CUBE_NODES_PER_AXIS;
  finish->cube.nodes = finish->nodes;
}

void ft_get_colour_cube_node_colour(uint32_t node, double linear_rec2020[3]) {
  const uint32_t size = FT_FINISH_CUBE_NODES_PER_AXIS;
  const uint32_t steps[3] = {node % size, node / size % size,
                             node / (size * size)};
  for(uint32_t channel = 0; channel < 3; channel++) {
    double sqrt_linear = (double)steps[channel] / (size - 1);
    linear_rec2020[channel] = sqrt_linear * sqrt_linear;
  }
}

void ft_fill_colour_cube_unchanged(ft_print_finish* finish) {
  open_colour_cube(finish);
  for(uint32_t node = 0; node < FT_FINISH_CUBE_NODES; node++) {
    double linear[3];
    ft_get_colour_cube_node_colour(node, linear);
    for(uint32_t channel = 0; channel < 3; channel++) {
      finish->nodes[3 * node + channel] = (float)linear[channel];
    }
  }
}

static int32_t compile_finish(const void* parameters, const ft_recipe* recipe,
                              ft_print_render* render, ft_err* error) {
  ft_finish_parameters guarded;
  ft_guard_finish(get_finish(parameters), recipe->mode, &guarded);
  const ft_finish_parameters* finish = &guarded;
  ft_print_finish* compiled = &render->compiled.finish;
  if(ft_validate_recipe(recipe, error) != 0) return -1;
  ft_compile_render_except_input_tables(recipe, &compiled->render);
  render->kind = FT_PRINT_KIND_FINISH;
  bool is_bw = recipe->mode == FT_RENDER_BW;
  for(uint32_t channel = 0; channel < 3; channel++) {
    bool is_unused_bw_channel = is_bw && channel != GREEN_CHANNEL;
    if(is_unused_bw_channel) continue;
    for(uint32_t index = 0; index < FT_RENDER_INPUT_SIZE; index++) {
      compiled->render.film_to_linear[channel][index] = (float)print_on_paper(
        recipe, finish, channel, ft_get_render_input_node_transmittance(index));
    }
  }

  compiled->has_colour_stage = finish_changes_colour(finish, recipe->mode);
  if(compiled->has_colour_stage == false) return 0;
  open_colour_cube(compiled);
  for(uint32_t node = 0; node < FT_FINISH_CUBE_NODES; node++) {
    double linear[3];
    double coloured[3];
    ft_get_colour_cube_node_colour(node, linear);
    ft_apply_finish_colour(finish, recipe->mode, linear, coloured);
    for(uint32_t k = 0; k < 3; k++) {
      compiled->nodes[3 * node + k] = (float)coloured[k];
    }
  }
  return 0;
}

void ft_interpolate_cube_tetrahedral(const ft_cube* cube,
                                     const float rgb_node_position[3],
                                     float out[3]) {
  int32_t size = cube->nodes_per_axis;
  int32_t corner[3];
  float fraction[3];
  for(uint32_t axis = 0; axis < 3; axis++) {
    corner[axis] = (int32_t)rgb_node_position[axis];
    if(corner[axis] > size - 2) corner[axis] = size - 2;
    fraction[axis] = rgb_node_position[axis] - (float)corner[axis];
  }
#define NODE_AT_CORNER_PLUS(red, green, blue)                                \
  (cube->nodes +                                                             \
   3 * (((size_t)(corner[2] + (blue)) * size + corner[1] + (green)) * size + \
        corner[0] +                                                          \
        (red)))
  const float* c000 = NODE_AT_CORNER_PLUS(0, 0, 0);
  const float* c100 = NODE_AT_CORNER_PLUS(1, 0, 0);
  const float* c010 = NODE_AT_CORNER_PLUS(0, 1, 0);
  const float* c001 = NODE_AT_CORNER_PLUS(0, 0, 1);
  const float* c110 = NODE_AT_CORNER_PLUS(1, 1, 0);
  const float* c101 = NODE_AT_CORNER_PLUS(1, 0, 1);
  const float* c011 = NODE_AT_CORNER_PLUS(0, 1, 1);
  const float* c111 = NODE_AT_CORNER_PLUS(1, 1, 1);
#undef NODE_AT_CORNER_PLUS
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

void ft_apply_finish(const ft_print_finish* finish, const float* transmittance,
                     float* linear_rec2020, size_t pixel_count) {
  ft_apply_render(&finish->render, transmittance, linear_rec2020, pixel_count);
  if(finish->has_colour_stage == false) return;
  const float top = (float)(FT_FINISH_CUBE_NODES_PER_AXIS - 1);
  for(size_t pixel = 0; pixel < pixel_count; pixel++) {
    float* colour = linear_rec2020 + 3 * pixel;
    float position[3];
    for(uint32_t k = 0; k < 3; k++) {
      float value = colour[k];
      if(!(value > 0)) value = 0;
      if(value > 1) value = 1;
      position[k] = sqrtf(value) * top;
    }
    float coloured[3];
    ft_interpolate_cube_tetrahedral(&finish->cube, position, coloured);
    for(uint32_t k = 0; k < 3; k++) {
      float value = coloured[k];
      if(!(value > 0)) value = 0;
      if(value > 1) value = 1;
      colour[k] = value;
    }
  }
}

const ft_print_module ft_print_module_finish = {
  .name = "finish",
  .set_recipe_paper = set_finish_recipe_paper,
  .compile = compile_finish};
