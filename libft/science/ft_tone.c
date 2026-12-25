/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_tone.h"

#include <math.h>

#include "ft_stats.h"

#define SHADOWS_AND_HIGHLIGHTS_STRENGTH 0.9
#define BLACKS_SHIFT_SRGB (21.0 / 255)
#define WHITES_SHIFT_SRGB (19.0 / 255)
#define MAX_SHIFT_PER_PRINT_RANGE_KEEPING_TONES_IN_ORDER 0.2
#define MIN_PRINT_RANGE_SRGB 1e-6
#define MAX_COLOUR_GAIN 4.0

static const double REC2020_LUMINANCE_WEIGHTS[3] = {0.2627, 0.6780, 0.0593};

bool ft_is_tone_zero(ft_tone tone) {
  return tone.blacks == 0 &&
         tone.shadows == 0 &&
         tone.highlights == 0 &&
         tone.whites == 0;
}

int32_t ft_check_tone(ft_tone tone, ft_err* error) {
  static const char* const NAMES[4] = {"blacks", "shadows", "highlights",
                                       "whites"};
  const int32_t values[4] = {tone.blacks, tone.shadows, tone.highlights,
                             tone.whites};
  for(uint32_t index = 0; index < 4; index++) {
    if(values[index] < -FT_TONE_MAX || values[index] > FT_TONE_MAX) {
      return ft_fail(error, "tone: %s %d is out of range (-%d..%d)",
                     NAMES[index], (int)values[index], FT_TONE_MAX,
                     FT_TONE_MAX);
    }
  }
  return 0;
}

static double clip_to_unit_range(double value) {
  if(!(value > 0)) return 0;
  if(value > 1) return 1;
  return value;
}

static double fourth_power(double value) {
  double square = value * value;
  return square * square;
}

static double limit_shift(double shift, double print_range) {
  double most = print_range * MAX_SHIFT_PER_PRINT_RANGE_KEEPING_TONES_IN_ORDER;
  return shift < most ? shift : most;
}

double ft_move_grey_tone(ft_tone tone, const ft_print_ends* ends,
                         double linear) {
  double encoded = ft_encode_srgb(linear);
  double range = ends->white_srgb - ends->black_srgb;
  if(!(range > MIN_PRINT_RANGE_SRGB)) return clip_to_unit_range(linear);
  double place = clip_to_unit_range((encoded - ends->black_srgb) / range);
  double outside_the_ends = encoded - (ends->black_srgb + place * range);
  place += (double)tone.shadows /
           FT_TONE_MAX *
           SHADOWS_AND_HIGHLIGHTS_STRENGTH *
           place *
           fourth_power(1 - place);
  place += (double)tone.highlights /
           FT_TONE_MAX *
           SHADOWS_AND_HIGHLIGHTS_STRENGTH *
           (1 - place) *
           fourth_power(place);
  double moved = ends->black_srgb + place * range + outside_the_ends;
  moved += (double)tone.blacks /
           FT_TONE_MAX *
           limit_shift(BLACKS_SHIFT_SRGB, range) *
           fourth_power(1 - place);
  moved += (double)tone.whites /
           FT_TONE_MAX *
           limit_shift(WHITES_SHIFT_SRGB, range) *
           fourth_power(place);
  return ft_decode_srgb(moved);
}

double ft_get_rec2020_luminance(const double linear_rec2020[3]) {
  double luminance = 0;
  for(uint32_t channel = 0; channel < 3; channel++) {
    luminance += REC2020_LUMINANCE_WEIGHTS[channel] * linear_rec2020[channel];
  }
  return luminance;
}

static double get_largest(const double rgb[3]) {
  double largest = rgb[0];
  if(rgb[1] > largest) largest = rgb[1];
  if(rgb[2] > largest) largest = rgb[2];
  return largest;
}

static void fade_to_grey_until_none_is_over(double limit, double grey,
                                            double rgb[3]) {
  double largest = get_largest(rgb);
  if(largest <= limit || !(largest > grey)) return;
  double kept = (limit - grey) / (largest - grey);
  for(uint32_t channel = 0; channel < 3; channel++) {
    rgb[channel] = grey + (rgb[channel] - grey) * kept;
  }
}

void ft_move_colour_tone(ft_tone tone, const ft_print_ends* ends,
                         const double linear_rec2020[3], double moved[3]) {
  double luminance =
    clip_to_unit_range(ft_get_rec2020_luminance(linear_rec2020));
  double wanted = ft_move_grey_tone(tone, ends, luminance);
  double gain =
    wanted < MAX_COLOUR_GAIN * luminance ? wanted / luminance : MAX_COLOUR_GAIN;
  double grey_to_add = wanted - gain * luminance;
  for(uint32_t channel = 0; channel < 3; channel++) {
    moved[channel] = gain * linear_rec2020[channel] + grey_to_add;
  }
  double limit = get_largest(linear_rec2020);
  fade_to_grey_until_none_is_over(limit > 1 ? limit : 1, wanted, moved);
}
