/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "ft_output_private.h"
#include "ft_stats.h"

#define PI 3.14159265358979323846
#define BOUNDARY_BISECTION_STEPS 40
#define OKLAB_CHROMA_ABOVE_EVERY_SPACE 0.6
#define ACES_COMPRESSOR_POWER 1.2
#define BT2020_ALPHA 1.09929682680944
#define BT2020_ALPHA_MINUS_1 0.09929682680944
#define BT2020_LINEAR_BELOW 0.018053968510807
#define BT2020_ENCODED_LINEAR_BELOW 0.081242858298635
#define BT2020_LINEAR_SLOPE 4.5
#define BT2020_EXPONENT 0.45
#define ADOBE_RGB_GAMMA (563.0 / 256.0)

typedef struct space_info {
  const char* description;
  double xy_red_green_blue_white[8];
} space_info;

static const space_info SPACES[] = {
  {.description = "sRGB",
   .xy_red_green_blue_white = {0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127,
                               0.3290}},
  {.description = "Display P3",
   .xy_red_green_blue_white = {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127,
                               0.3290}},
  {.description = "Adobe RGB (1998)",
   .xy_red_green_blue_white = {0.640, 0.330, 0.210, 0.710, 0.150, 0.060, 0.3127,
                               0.3290}},
  {.description = "Rec. ITU-R BT.2020",
   .xy_red_green_blue_white = {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127,
                               0.3290}},
};
#define SPACE_COUNT (sizeof SPACES / sizeof SPACES[0])

static bool is_finite_float(float value) { return value - value == 0; }

static bool is_finite_double(double value) { return value - value == 0; }

const char* ft_describe_space(ft_space space) {
  return (unsigned)space < SPACE_COUNT ? SPACES[space].description : "?";
}

void ft_get_space_primaries(ft_space space, double xy_red_green_blue_white[8]) {
  size_t index_or_srgb = (unsigned)space < SPACE_COUNT ? (size_t)space : 0;
  memcpy(xy_red_green_blue_white, SPACES[index_or_srgb].xy_red_green_blue_white,
         8 * sizeof *xy_red_green_blue_white);
}

static double get_determinant3_by_first_row(const double m[9]) {
  return m[0] * (m[4] * m[8] - m[5] * m[7]) -
         m[1] * (m[3] * m[8] - m[5] * m[6]) +
         m[2] * (m[3] * m[7] - m[4] * m[6]);
}

int32_t ft_invert_matrix3(const double matrix[9], double inverse[9]) {
  const double* m = matrix;
  double determinant = get_determinant3_by_first_row(m);
  if(!(fabs(determinant) > 1e-12)) return -1;
  inverse[0] = (m[4] * m[8] - m[5] * m[7]) / determinant;
  inverse[1] = (m[2] * m[7] - m[1] * m[8]) / determinant;
  inverse[2] = (m[1] * m[5] - m[2] * m[4]) / determinant;
  inverse[3] = (m[5] * m[6] - m[3] * m[8]) / determinant;
  inverse[4] = (m[0] * m[8] - m[2] * m[6]) / determinant;
  inverse[5] = (m[2] * m[3] - m[0] * m[5]) / determinant;
  inverse[6] = (m[3] * m[7] - m[4] * m[6]) / determinant;
  inverse[7] = (m[1] * m[6] - m[0] * m[7]) / determinant;
  inverse[8] = (m[0] * m[4] - m[1] * m[3]) / determinant;
  return 0;
}

static void multiply_matrices3_row_major(const double left[9],
                                         const double right[9],
                                         double product[9]) {
  for(uint32_t row = 0; row < 3; row++) {
    for(uint32_t column = 0; column < 3; column++) {
      product[3 * row + column] = left[3 * row] * right[column] +
                                  left[3 * row + 1] * right[3 + column] +
                                  left[3 * row + 2] * right[6 + column];
    }
  }
}

static void multiply_matrix_vector(const double matrix[9],
                                   const double vector[3], double result[3]) {
  result[0] =
    matrix[0] * vector[0] + matrix[1] * vector[1] + matrix[2] * vector[2];
  result[1] =
    matrix[3] * vector[0] + matrix[4] * vector[1] + matrix[5] * vector[2];
  result[2] =
    matrix[6] * vector[0] + matrix[7] * vector[1] + matrix[8] * vector[2];
}

void ft_compute_rgb_to_xyz(const double xy_red_green_blue_white[8],
                           double matrix[9]) {
  const double* xy = xy_red_green_blue_white;
  double primary_xyz_columns_at_y1[9];
  for(uint32_t primary = 0; primary < 3; primary++) {
    double x = xy[2 * primary];
    double y = xy[2 * primary + 1];
    primary_xyz_columns_at_y1[primary] = x / y;
    primary_xyz_columns_at_y1[3 + primary] = 1;
    primary_xyz_columns_at_y1[6 + primary] = (1 - x - y) / y;
  }
  double white[3] = {xy[6] / xy[7], 1, (1 - xy[6] - xy[7]) / xy[7]};
  double inverse[9];
  double scales_so_rgb_sums_to_white[3];
  ft_invert_matrix3(primary_xyz_columns_at_y1, inverse);
  multiply_matrix_vector(inverse, white, scales_so_rgb_sums_to_white);
  for(uint32_t index = 0; index < 9; index++) {
    matrix[index] =
      primary_xyz_columns_at_y1[index] * scales_so_rgb_sums_to_white[index % 3];
  }
}

static double encode_bt2020(double value) {
  if(value < BT2020_LINEAR_BELOW) return BT2020_LINEAR_SLOPE * value;
  return BT2020_ALPHA * pow(value, BT2020_EXPONENT) - BT2020_ALPHA_MINUS_1;
}

static double decode_bt2020(double value) {
  if(value < BT2020_ENCODED_LINEAR_BELOW) return value / BT2020_LINEAR_SLOPE;
  return pow((value + BT2020_ALPHA_MINUS_1) / BT2020_ALPHA,
             1 / BT2020_EXPONENT);
}

double ft_encode_space(ft_space space, double value) {
  if(!(value > 0)) return 0;
  if(value >= 1) return 1;
  if(space == FT_SPACE_ADOBE_RGB) return pow(value, 256.0 / 563.0);
  if(space == FT_SPACE_REC2020) return encode_bt2020(value);
  return ft_encode_srgb(value);
}

double ft_decode_space(ft_space space, double value) {
  if(!(value > 0)) return 0;
  if(value >= 1) return 1;
  if(space == FT_SPACE_ADOBE_RGB) return pow(value, ADOBE_RGB_GAMMA);
  if(space == FT_SPACE_REC2020) return decode_bt2020(value);
  return ft_decode_srgb(value);
}

static const double OTTOSSON_M1_ROWS_SCALED_SO_D65_IS_LMS_1[9] = {
  0.8190224426, 0.3619062605, -0.1288737860, 0.0329836559, 0.9292868603,
  0.0361446659, 0.0481771938, 0.2642395277,  0.6335478283,
};
static const double OTTOSSON_M2[9] = {
  0.2104542553, 0.7936177850, -0.0040720468, 1.9779984951,  -2.4285922050,
  0.4505937099, 0.0259040371, 0.7827717662,  -0.8086757660,
};

static const double LMS_TO_XYZ_EXACT_INVERSE[9] = {
  1.2268798683314697,    -0.55781499359524622, 0.28139105244024526,
  -0.040575747350531759, 1.1122868053781236,   -0.071711058134508787,
  -0.076372944091338227, -0.42149332243093923, 1.5869240173438854,
};
static const double LAB_TO_LMS_EXACT_INVERSE[9] = {
  0.9999999984505199, 0.39633779217376786,   0.21580375806075877,
  1.0000000088817607, -0.10556134232365634,  -0.063854174771705893,
  1.0000000546724108, -0.089484182094965753, -1.2914855378640917,
};

void ft_convert_xyz_to_oklab(const double xyz_d65[3], double lab[3]) {
  double lms[3];
  multiply_matrix_vector(OTTOSSON_M1_ROWS_SCALED_SO_D65_IS_LMS_1, xyz_d65, lms);
  lms[0] = cbrt(lms[0]);
  lms[1] = cbrt(lms[1]);
  lms[2] = cbrt(lms[2]);
  multiply_matrix_vector(OTTOSSON_M2, lms, lab);
}

void ft_convert_oklab_to_xyz(const double lab[3], double xyz_d65[3]) {
  double lms[3];
  multiply_matrix_vector(LAB_TO_LMS_EXACT_INVERSE, lab, lms);
  lms[0] = lms[0] * lms[0] * lms[0];
  lms[1] = lms[1] * lms[1] * lms[1];
  lms[2] = lms[2] * lms[2] * lms[2];
  multiply_matrix_vector(LMS_TO_XYZ_EXACT_INVERSE, lms, xyz_d65);
}

static double get_tolerance_scaled_with_luminance(double lightness) {
  double tolerance = 1e-7 * lightness * lightness * lightness;
  if(tolerance < 1e-12) tolerance = 1e-12;
  return tolerance;
}

static double find_max_chroma_by_bisection(const double xyz_to_linear_rgb[9],
                                           double lightness, double hue) {
  if(lightness <= 0 || lightness >= 1) return 0;
  double low = 0;
  double high = OKLAB_CHROMA_ABOVE_EVERY_SPACE;
  double hue_cos = cos(hue);
  double hue_sin = sin(hue);
  double tolerance = get_tolerance_scaled_with_luminance(lightness);
  for(uint32_t step = 0; step < BOUNDARY_BISECTION_STEPS; step++) {
    double chroma = 0.5 * (low + high);
    double lab[3] = {lightness, chroma * hue_cos, chroma * hue_sin};
    double xyz[3];
    double rgb[3];
    ft_convert_oklab_to_xyz(lab, xyz);
    multiply_matrix_vector(xyz_to_linear_rgb, xyz, rgb);
    bool is_inside = true;
    for(uint32_t channel = 0; channel < 3; channel++) {
      if(!(rgb[channel] >= -tolerance && rgb[channel] <= 1 + tolerance)) {
        is_inside = false;
      }
    }
    if(is_inside) {
      low = chroma;
    } else {
      high = chroma;
    }
  }
  return low;
}

static double get_value_at_curve_entry(uint32_t index) {
  double square_root =
    (double)index / (FT_OUTPUT_SQRT_INDEXED_CURVE_ENTRIES - 1);
  return square_root * square_root;
}

int32_t ft_compile_output(ft_space space, ft_gamut gamut, ft_output* output,
                          ft_err* error) {
  if((unsigned)space >= SPACE_COUNT) {
    return ft_fail(error, "output: unknown colour space %d", (int)space);
  }
  if(gamut != FT_GAMUT_SOFT && gamut != FT_GAMUT_CLIP) {
    return ft_fail(error, "output: unknown gamut mode %d", (int)gamut);
  }
  memset(output, 0, sizeof *output);
  output->space = space;
  output->gamut = gamut;

  double xy[8];
  double target_to_xyz[9];
  double xyz_to_target[9];
  double rec2020_to_xyz[9];
  double xyz_to_rec2020[9];
  double rec2020_to_target[9];
  ft_get_space_primaries(space, xy);
  ft_compute_rgb_to_xyz(xy, target_to_xyz);
  ft_invert_matrix3(target_to_xyz, xyz_to_target);
  ft_get_space_primaries(FT_SPACE_REC2020, xy);
  ft_compute_rgb_to_xyz(xy, rec2020_to_xyz);
  ft_invert_matrix3(rec2020_to_xyz, xyz_to_rec2020);
  multiply_matrices3_row_major(xyz_to_target, rec2020_to_xyz,
                               rec2020_to_target);
  for(uint32_t index = 0; index < 9; index++) {
    output->linear_rec2020_to_linear_target[index] =
      (float)rec2020_to_target[index];
    output->target_linear_to_xyz[index] = target_to_xyz[index];
    output->xyz_to_target_linear[index] = xyz_to_target[index];
  }
  if(gamut == FT_GAMUT_SOFT) {
    for(uint32_t step = 0; step <= FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS; step++) {
      for(uint32_t hue_step = 0; hue_step <= FT_OUTPUT_BOUNDARY_HUE_STEPS;
          hue_step++) {
        double lightness = (double)step / FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS;
        double hue = 2 * PI * hue_step / FT_OUTPUT_BOUNDARY_HUE_STEPS;
        output->target_max_chroma[step][hue_step] =
          (float)find_max_chroma_by_bisection(xyz_to_target, lightness, hue);
        output->rec2020_max_chroma[step][hue_step] =
          (float)find_max_chroma_by_bisection(xyz_to_rec2020, lightness, hue);
      }
    }
  }
  for(uint32_t index = 0; index < FT_OUTPUT_SQRT_INDEXED_CURVE_ENTRIES;
      index++) {
    output->curve_by_sqrt_value[index] =
      (float)ft_encode_space(space, get_value_at_curve_entry(index));
  }
  return 0;
}

static double wrap_into_0_to(double value, double period) {
  return value - floor(value / period) * period;
}

static double look_up_max_chroma_bilinear(
  const float table[FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS + 1]
                   [FT_OUTPUT_BOUNDARY_HUE_STEPS + 1],
  double lightness, double hue_radians_any_range) {
  double x = lightness * FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS;
  double y = hue_radians_any_range / (2 * PI) * FT_OUTPUT_BOUNDARY_HUE_STEPS;
  if(!is_finite_double(x) || !is_finite_double(y)) return 0;
  y = wrap_into_0_to(y, FT_OUTPUT_BOUNDARY_HUE_STEPS);
  if(x < 0) x = 0;
  if(x > FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS) {
    x = FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS;
  }
  int32_t row = (int32_t)x;
  int32_t column = (int32_t)y;
  if(row >= FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS) {
    row = FT_OUTPUT_BOUNDARY_LIGHTNESS_STEPS - 1;
  }
  if(column >= FT_OUTPUT_BOUNDARY_HUE_STEPS) {
    column = FT_OUTPUT_BOUNDARY_HUE_STEPS - 1;
  }
  double row_weight = x - row;
  double column_weight = y - column;
  return (1 - row_weight) * ((1 - column_weight) * table[row][column] +
                             column_weight * table[row][column + 1]) +
         row_weight * ((1 - column_weight) * table[row + 1][column] +
                       column_weight * table[row + 1][column + 1]);
}

static double compress_chroma_aces(double chroma, double knee,
                                   double source_max, double target_max) {
  double above_knee = chroma - knee;
  double source_room = source_max - knee;
  double target_room = target_max - knee;
  if(above_knee <= 0) return chroma;
  if(target_room <= 0) return target_max;
  bool does_source_fit = source_room <= target_room;
  if(does_source_fit) return chroma < target_max ? chroma : target_max;
  double scale =
    source_room / pow(pow(source_room / target_room, ACES_COMPRESSOR_POWER) - 1,
                      1 / ACES_COMPRESSOR_POWER);
  return knee +
         above_knee / pow(1 + pow(above_knee / scale, ACES_COMPRESSOR_POWER),
                          1 / ACES_COMPRESSOR_POWER);
}

static void clamp_rgb(float rgb[3]) {
  for(uint32_t channel = 0; channel < 3; channel++) {
    if(!(rgb[channel] > 0)) {
      rgb[channel] = 0;
    } else if(!(rgb[channel] < 1)) {
      rgb[channel] = 1;
    }
  }
}

void ft_borrow_output_tables(const ft_output* output,
                             ft_output_tables* tables) {
  tables->is_soft_gamut = output->gamut == FT_GAMUT_SOFT;
  tables->is_clip_only =
    output->gamut == FT_GAMUT_CLIP || output->space == FT_SPACE_REC2020;
  tables->linear_rec2020_to_linear_target =
    output->linear_rec2020_to_linear_target;
  tables->target_linear_to_xyz = output->target_linear_to_xyz;
  tables->xyz_to_target_linear = output->xyz_to_target_linear;
  tables->target_max_chroma = &output->target_max_chroma[0][0];
  tables->rec2020_max_chroma = &output->rec2020_max_chroma[0][0];
  tables->curve_by_sqrt_value = output->curve_by_sqrt_value;
}

static void set_black(float rgb[3]) {
  rgb[0] = 0;
  rgb[1] = 0;
  rgb[2] = 0;
}

void ft_map_output_gamut(const ft_output* output, float linear_target_rgb[3]) {
  float* rgb = linear_target_rgb;
  if(is_finite_float(rgb[0]) == false ||
     is_finite_float(rgb[1]) == false ||
     is_finite_float(rgb[2]) == false) {
    set_black(rgb);
    return;
  }
  if(output->gamut == FT_GAMUT_CLIP || output->space == FT_SPACE_REC2020) {
    clamp_rgb(rgb);
    return;
  }
  double linear[3] = {rgb[0], rgb[1], rgb[2]};
  double xyz[3];
  double lab[3];
  multiply_matrix_vector(output->target_linear_to_xyz, linear, xyz);
  ft_convert_xyz_to_oklab(xyz, lab);
  double chroma = sqrt(lab[1] * lab[1] + lab[2] * lab[2]);
  double hue = atan2(lab[2], lab[1]);
  bool has_overflowed_the_cube_root =
    chroma - chroma != 0 || hue - hue != 0 || lab[0] - lab[0] != 0;
  if(has_overflowed_the_cube_root) {
    set_black(rgb);
    return;
  }
  double lightness = lab[0] > 0 ? (lab[0] < 1 ? lab[0] : 1) : 0;
  double target_chroma =
    look_up_max_chroma_bilinear(output->target_max_chroma, lightness, hue);
  double knee = FT_OUTPUT_KNEE_SHARE_OF_BOUNDARY * target_chroma;
  bool is_untouched = chroma <= knee || chroma <= FT_OUTPUT_GREY_MAX_CHROMA;
  if(is_untouched) {
    clamp_rgb(rgb);
    return;
  }
  double source_chroma =
    look_up_max_chroma_bilinear(output->rec2020_max_chroma, lightness, hue);
  bool is_beyond_rec2020 = source_chroma < chroma;
  if(is_beyond_rec2020) source_chroma = chroma;
  chroma = compress_chroma_aces(chroma, knee, source_chroma, target_chroma);
  lab[0] = lightness;
  lab[1] = chroma * cos(hue);
  lab[2] = chroma * sin(hue);
  ft_convert_oklab_to_xyz(lab, xyz);
  multiply_matrix_vector(output->xyz_to_target_linear, xyz, linear);
  rgb[0] = (float)linear[0];
  rgb[1] = (float)linear[1];
  rgb[2] = (float)linear[2];
  clamp_rgb(rgb);
}

static float encode_through_curve_table(const ft_output* output, float value) {
  const float* curve = output->curve_by_sqrt_value;
  const int32_t last = FT_OUTPUT_SQRT_INDEXED_CURVE_ENTRIES - 1;
  if(!(value > 0)) return curve[0];
  if(value >= 1) return curve[last];
  float position = sqrtf(value) * (FT_OUTPUT_SQRT_INDEXED_CURVE_ENTRIES - 1);
  int32_t index = (int32_t)position;
  if(index >= last) return curve[last];
  float fraction = position - (float)index;
  return curve[index] + fraction * (curve[index + 1] - curve[index]);
}

void ft_apply_output(const ft_output* output, const float* linear_rec2020,
                     float* encoded_target, size_t pixel_count) {
  const float* m = output->linear_rec2020_to_linear_target;
  for(size_t pixel = 0; pixel < pixel_count; pixel++) {
    float red = linear_rec2020[3 * pixel];
    float green = linear_rec2020[3 * pixel + 1];
    float blue = linear_rec2020[3 * pixel + 2];
    if(is_finite_float(red) == false ||
       is_finite_float(green) == false ||
       is_finite_float(blue) == false) {
      red = 0;
      green = 0;
      blue = 0;
    }
    float target[3];
    target[0] = m[0] * red + m[1] * green + m[2] * blue;
    target[1] = m[3] * red + m[4] * green + m[5] * blue;
    target[2] = m[6] * red + m[7] * green + m[8] * blue;
    ft_map_output_gamut(output, target);
    for(uint32_t channel = 0; channel < 3; channel++) {
      encoded_target[3 * pixel + channel] =
        encode_through_curve_table(output, target[channel]);
    }
  }
}

static uint32_t hash_lowbias32(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352du;
  x ^= x >> 15;
  x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}

static double get_tpdf_dither_from_sample_number(uint32_t sample) {
  double first_uniform = hash_lowbias32(2 * sample) / 4294967296.0;
  double second_uniform = hash_lowbias32(2 * sample + 1) / 4294967296.0;
  return first_uniform - second_uniform;
}

void ft_quantise_output8(const float* encoded, uint8_t* bytes,
                         size_t pixel_count, size_t first_pixel_in_image) {
  for(size_t index = 0; index < pixel_count * 3; index++) {
    float value = encoded[index];
    if(!(value > 0)) {
      bytes[index] = 0;
      continue;
    }
    if(value >= 1) {
      bytes[index] = 255;
      continue;
    }
    uint32_t sample = (uint32_t)(first_pixel_in_image * 3 + index);
    double quantised =
      floor(value * 255.0 + 0.5 + get_tpdf_dither_from_sample_number(sample));
    if(quantised < 0) quantised = 0;
    if(quantised > 255) quantised = 255;
    bytes[index] = (uint8_t)quantised;
  }
}
