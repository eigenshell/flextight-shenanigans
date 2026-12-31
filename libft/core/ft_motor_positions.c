/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_motor_positions.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft_focus.h"
#include "ft_focus_text.h"
#include "ft_format.h"

#define FLEXCOLOR_PIXEL_PITCH_CM 0.0009
#define CM_PER_INCH 2.54
#define SCALE_OFF_ITS_DRUM_VALUE_MAX 0.10
#define SCALE_STEP_CHECKED_PPI 100.0

#define COLUMN_CCD FT_MOTOR_POSITIONS_CCD
#define COLUMN_OPTIC FT_MOTOR_POSITIONS_OPTIC
#define COLUMN_DRUM FT_MOTOR_POSITIONS_DRUM

static const uint32_t FOCUS_POINT_SLOTS_PIVOT_SECOND[] = {3, 16, 7, 18};
#define FOCUS_POINT_COUNT 4
#define FLEXCOLOR_DRUM_PER_PPI 100
#define FOCUS_POINT_CCD_MIN_STEPS 50000
#define FOCUS_POINT_LENS_MIN_STEPS 208000

typedef struct flexcolor_lens_constants {
  float k0;
  float k1;
  float k2;
  float k3;
} flexcolor_lens_constants;

static bool is_focus_point_plausible(int64_t ccd_steps, int64_t lens_steps) {
  return ccd_steps >= FOCUS_POINT_CCD_MIN_STEPS &&
         ccd_steps <= FT_SCAN_CCD_MAX_STEPS &&
         lens_steps >= FOCUS_POINT_LENS_MIN_STEPS &&
         lens_steps <= FT_SCAN_LENS_MAX_STEPS &&
         lens_steps - ccd_steps >= FT_SCAN_GAP_MIN_STEPS;
}

static int32_t check_focus_points(const ft_motor_positions_page* page,
                                  ft_err* error) {
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    if(page->has_slot[slot] == false) {
      return ft_fail(error, "motor positions: no focus point %u",
                     (unsigned)slot);
    }
    int64_t ccd_steps = page->slot_ccd_optic_drum_steps[slot][COLUMN_CCD];
    int64_t lens_steps = page->slot_ccd_optic_drum_steps[slot][COLUMN_OPTIC];
    if(is_focus_point_plausible(ccd_steps, lens_steps) == false) {
      return ft_fail(error,
                     "motor positions: focus point %u (CCD %lld, OPTIC %lld) "
                     "is outside the safe motor range",
                     (unsigned)slot, (long long)ccd_steps,
                     (long long)lens_steps);
    }
  }
  return 0;
}

static flexcolor_lens_constants solve_flexcolor_lens_through_focus_points(
  const ft_motor_positions_page* page) {
  float ccd[FOCUS_POINT_COUNT];
  float lens[FOCUS_POINT_COUNT];
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    ccd[point] = (float)page->slot_ccd_optic_drum_steps[slot][COLUMN_CCD];
    lens[point] = (float)page->slot_ccd_optic_drum_steps[slot][COLUMN_OPTIC];
  }
  float pivot_lens = lens[1];
  float pivot_ccd = ccd[1];
  float pivot_lens_squared = pivot_lens * pivot_lens;
  float pivot_lens_times_ccd = pivot_lens * pivot_ccd;

  float first_ccd_gap = pivot_ccd - ccd[0];
  float first_lens_slope = (pivot_lens - lens[0]) / first_ccd_gap;
  float first_square_slope =
    (pivot_lens_squared - lens[0] * lens[0]) / first_ccd_gap;
  float first_product_slope =
    (pivot_lens_times_ccd - lens[0] * ccd[0]) / first_ccd_gap;

  float last_ccd_gap = pivot_ccd - ccd[3];
  float last_lens_slope = (pivot_lens - lens[3]) / last_ccd_gap;

  float third_ccd_gap = pivot_ccd - ccd[2];
  float third_lens_rest =
    (pivot_lens - lens[2]) - first_lens_slope * third_ccd_gap;
  float product_term = ((pivot_lens_times_ccd - lens[2] * ccd[2]) -
                        third_ccd_gap * first_product_slope) /
                       third_lens_rest;
  float square_term = ((pivot_lens_squared - lens[2] * lens[2]) -
                       first_square_slope * third_ccd_gap) /
                      third_lens_rest;
  float square_rest = first_square_slope - first_lens_slope * square_term;
  float product_rest = first_product_slope - first_lens_slope * product_term;

  float step_ratio =
    (((pivot_lens_times_ccd - lens[3] * ccd[3]) / last_ccd_gap -
      last_lens_slope * product_term) -
     product_rest) /
    (((pivot_lens_squared - lens[3] * lens[3]) / last_ccd_gap -
      last_lens_slope * square_term) -
     square_rest);
  float lens_offset = square_rest * step_ratio - product_rest;

  float inverse_square_of_lens_step =
    ((((pivot_lens * (square_term - product_term / step_ratio) -
        pivot_lens * pivot_lens) +
       pivot_ccd * (square_rest - product_rest / step_ratio) +
       pivot_lens_times_ccd / step_ratio +
       lens_offset * lens_offset +
       square_term * step_ratio * square_rest) -
      square_rest * product_term) -
     square_term * product_rest) +
    (product_term * product_rest) / step_ratio;

  flexcolor_lens_constants constants;
  constants.k3 = (float)(1.0 / sqrt((double)inverse_square_of_lens_step));
  constants.k2 = constants.k3 / step_ratio;
  constants.k1 = 1.0f - lens_offset * constants.k3;
  constants.k0 =
    2.0f - constants.k3 * ((lens_offset + lens_offset + square_term) -
                           product_term / step_ratio);
  return constants;
}

static bool is_positive_and_finite(double value) {
  return isfinite(value) && value > 0;
}

static int32_t write_focus_txt(const flexcolor_lens_constants* constants,
                               const ft_motor_positions_page* page,
                               char* focus_txt, size_t capacity,
                               size_t* length_bytes, ft_err* error) {
  double focal_length_steps = 1.0 / (double)constants->k3;
  double ccd_focal_length_steps = 1.0 / (double)constants->k2;
  double film_steps = (double)constants->k1 / (double)constants->k3;
  double image_distance_offset_steps =
    (double)constants->k0 / (double)constants->k2 - film_steps;
  double pixel_pitch_inches = FLEXCOLOR_PIXEL_PITCH_CM / CM_PER_INCH;
  if(is_positive_and_finite(focal_length_steps) == false ||
     is_positive_and_finite(ccd_focal_length_steps) == false ||
     is_positive_and_finite(film_steps) == false ||
     isfinite(image_distance_offset_steps) == false) {
    return ft_fail(error, "motor positions: the focus points fit no lens");
  }
  size_t length =
    ft_format(focus_txt, capacity,
              FT_FOCUS_TXT_OF_SCANNERS_POSITIONS_START
              "%s\n"
              "film = %.17g\nw = %.17g\nfl = %.17g\n"
              "flc = %.17g\np = %.17g\n",
              page->scanner_id, film_steps, image_distance_offset_steps,
              focal_length_steps, ccd_focal_length_steps, pixel_pitch_inches);
  uint32_t centre_slot = FT_MOTOR_POSITIONS_CCD_CENTRE_SLOT;
  if(length < capacity && page->has_slot[centre_slot]) {
    const int32_t* steps = page->slot_ccd_optic_drum_steps[centre_slot];
    length +=
      ft_format(focus_txt + length, capacity - length, "slot = %d %d %d %d\n",
                (int)centre_slot, (int)steps[COLUMN_CCD],
                (int)steps[COLUMN_OPTIC], (int)steps[COLUMN_DRUM]);
  }
  if(length >= capacity) {
    return ft_fail(error, "motor positions: focus.txt does not fit");
  }
  *length_bytes = length;
  return 0;
}

static double find_scale_of_point_ppi(const flexcolor_lens_constants* constants,
                                      int64_t lens_steps) {
  double object_distance_less_one_focal_length =
    (double)constants->k1 - (double)constants->k3 * (double)lens_steps - 1.0;
  return CM_PER_INCH /
         (FLEXCOLOR_PIXEL_PITCH_CM * object_distance_less_one_focal_length);
}

static int32_t check_points_against_their_scales(
  const flexcolor_lens_constants* constants,
  const ft_motor_positions_page* page, ft_err* error) {
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    const int32_t* steps = page->slot_ccd_optic_drum_steps[slot];
    double stored_ppi = (double)steps[COLUMN_DRUM] / FLEXCOLOR_DRUM_PER_PPI;
    double fitted_ppi = find_scale_of_point_ppi(constants, steps[COLUMN_OPTIC]);
    bool agree = fabs(fitted_ppi - stored_ppi) <=
                 stored_ppi * SCALE_OFF_ITS_DRUM_VALUE_MAX;
    if(agree == false) {
      return ft_fail(error,
                     "motor positions: focus point %u is stored for %.0f "
                     "ppi and does not fit the others there",
                     (unsigned)slot, stored_ppi);
    }
  }
  return 0;
}

static int32_t check_every_scale_is_safe(const char* focus_txt, size_t length,
                                         ft_err* error) {
  ft_lens lens;
  if(ft_parse_lens(&lens, focus_txt, length, error) != 0) return -1;
  for(double scale_ppi = FT_CURVE_TRUSTED_MIN_SCALE_PPI;
      scale_ppi <= FT_SCALE_MAX_PPI; scale_ppi += SCALE_STEP_CHECKED_PPI) {
    int64_t ccd_steps;
    int64_t lens_steps;
    if(ft_find_optics_positions(&lens, scale_ppi, &ccd_steps, &lens_steps) !=
         0 ||
       ft_are_positions_safe(ccd_steps, lens_steps) == false) {
      return ft_fail(error,
                     "motor positions: the curve leaves the safe motor "
                     "range at %.0f ppi",
                     scale_ppi);
    }
  }
  return 0;
}

int32_t ft_make_focus_txt_of_motor_positions_page(
  const ft_motor_positions_page* page, char* focus_txt, size_t capacity,
  size_t* length_bytes, ft_err* error) {
  if(check_focus_points(page, error) != 0) return -1;
  flexcolor_lens_constants constants =
    solve_flexcolor_lens_through_focus_points(page);
  if(check_points_against_their_scales(&constants, page, error) != 0 ||
     write_focus_txt(&constants, page, focus_txt, capacity, length_bytes,
                     error) != 0) {
    return -1;
  }
  return check_every_scale_is_safe(focus_txt, *length_bytes, error);
}
