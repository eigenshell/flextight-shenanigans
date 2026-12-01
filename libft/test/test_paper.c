/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_print_file.h"
#include "test/ftest.h"

#define PI 3.14159265358979323846
#define FINE_RING_CHROMA_SLACK 0.02
#define FINE_RING_TURN_SLACK_DEGREES 0.5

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

static void multiply(const double* m, const double* in, double* out) {
  for(uint32_t r = 0; r < 3; r++) {
    out[r] = m[3 * r] * in[0] + m[3 * r + 1] * in[1] + m[3 * r + 2] * in[2];
  }
}

static void to_lab(const double* rgb, double* lab) {
  double lms[3];
  multiply(REC2020_TO_LMS, rgb, lms);
  for(uint32_t k = 0; k < 3; k++) lms[k] = cbrt(lms[k]);
  multiply(LMS_TO_LAB, lms, lab);
}

static void to_rgb(const double* lab, double* rgb) {
  double lms[3];
  multiply(LAB_TO_LMS, lab, lms);
  for(uint32_t k = 0; k < 3; k++) lms[k] = lms[k] * lms[k] * lms[k];
  multiply(LMS_TO_REC2020, lms, rgb);
}

typedef struct worst_on_a_finer_ring {
  double lowest_chroma_ratio;
  double highest_chroma_ratio;
  double largest_turn_degrees;
  double largest_skin_turn_degrees;
} worst_on_a_finer_ring;

static worst_on_a_finer_ring measure(const ft_finish_parameters* finish) {
  worst_on_a_finer_ring w = {9, 0, 0, 0};
  for(double lightness = 0.4; lightness < 0.85; lightness += 0.1) {
    for(int32_t hue = 0; hue < 360; hue += 2) {
      double radians = hue * PI / 180;
      double lab[3] = {lightness, 0.09 * cos(radians), 0.09 * sin(radians)};
      double rgb[3];
      double out[3];
      to_rgb(lab, rgb);
      ft_apply_finish_colour(finish, FT_RENDER_NEGATIVE, rgb, out);
      to_lab(out, lab);
      double ratio = sqrt(lab[1] * lab[1] + lab[2] * lab[2]) / 0.09;
      double turn =
        fabs(fmod(atan2(lab[2], lab[1]) * 180 / PI - hue + 540, 360) - 180);
      if(ratio < w.lowest_chroma_ratio) w.lowest_chroma_ratio = ratio;
      if(ratio > w.highest_chroma_ratio) w.highest_chroma_ratio = ratio;
      if(turn > w.largest_turn_degrees) w.largest_turn_degrees = turn;
      if(hue >= 40 && hue <= 70 && turn > w.largest_skin_turn_degrees) {
        w.largest_skin_turn_degrees = turn;
      }
    }
  }
  return w;
}

static bool is_inside(worst_on_a_finer_ring w) {
  return w.lowest_chroma_ratio >=
           FT_FINISH_MIN_CHROMA_RATIO - FINE_RING_CHROMA_SLACK &&
         w.highest_chroma_ratio <=
           FT_FINISH_MAX_CHROMA_RATIO + FINE_RING_CHROMA_SLACK &&
         w.largest_turn_degrees <=
           FT_FINISH_MAX_HUE_TURN_DEGREES + FINE_RING_TURN_SLACK_DEGREES &&
         w.largest_skin_turn_degrees <=
           FT_FINISH_MAX_SKIN_HUE_TURN_DEGREES + FINE_RING_TURN_SLACK_DEGREES;
}

static ft_err error;

static void test_paper_ids_are_unique_and_fit_a_print_file(void) {
  const ft_paper* paper;
  uint32_t count = 0;
  for(uint32_t i = 0; (paper = ft_get_paper_at(i)) != NULL; i++) {
    count++;
    CHECK(strlen(paper->id) > 0 && strlen(paper->id) < FT_PRINT_ID_BYTES);
    CHECK(strlen(paper->display_name) > 0);
    CHECK(paper->film_mode_bits != 0);
    CHECK(ft_find_paper(paper->id) == paper);
    for(uint32_t j = 0; j < i; j++) {
      CHECK(strcmp(ft_get_paper_at(j)->id, paper->id) != 0);
    }
  }
  CHECK(count == 15);
  CHECK(ft_find_paper("") == NULL && ft_find_paper("kodak") == NULL);
}

static void test_a_paper_prints_only_its_film_types(void) {
  const ft_emulsion* gold = ft_find_emulsion("kodak-gold-200");
  const ft_emulsion* velvia = ft_find_emulsion("fujichrome-velvia-100");
  const ft_emulsion* tmax = ft_find_emulsion("kodak-t-max-100");
  CHECK(gold && velvia && tmax);
  CHECK(ft_check_paper(ft_find_paper("kodak-endura"), gold, &error) == 0);
  CHECK(ft_check_paper(ft_find_paper("ilfochrome"), velvia, &error) == 0);
  CHECK(ft_check_paper(ft_find_paper("ilford-fb-grade-3"), tmax, &error) == 0);
  CHECK(ft_check_paper(ft_find_paper("ilfochrome"), gold, &error) == -1);
  CHECK(strcmp(error.message,
               "Ilfochrome Classic prints slides; "
               "kodak-gold-200 is colour negative") == 0);
  CHECK(ft_check_paper(ft_find_paper("kodak-endura"), tmax, &error) == -1);
}

static void test_generic_emulsions_print_on_their_own_only(void) {
  CHECK(ft_check_paper(ft_find_paper("kodak-endura"),
                       ft_find_emulsion("generic-neg"), &error) == -1);
  CHECK(strcmp(error.message,
               "generic-neg prints on its own only (no papers)") == 0);
}

static void
test_a_change_multiplies_factors_adds_shifts_and_cancels_opposite_tints(void) {
  const ft_emulsion* gold = ft_find_emulsion("kodak-gold-200");
  ft_finish_parameters none = ft_finish_neutral;
  none.paper_black_density = 0;
  ft_finish_parameters out;
  const ft_finish_parameters* stock = gold->print_parameters;
  ft_change_finish(stock, &none, &out);
  CHECK(memcmp(&out, stock, sizeof out) == 0);
  ft_finish_parameters change = none;
  change.contrast_factor = 1.1f;
  change.bands[3].chroma_factor = 1.2f;
  change.bands[3].hue_turn_degrees = 3;
  change.paper_black_density = 2.3f;
  change.cast_shift[0] = 0.01f;
  change.highlight_tint.target_hue_degrees =
    stock->highlight_tint.target_hue_degrees + 180;
  change.highlight_tint.oklab_chroma_amount =
    stock->highlight_tint.oklab_chroma_amount;
  ft_change_finish(stock, &change, &out);
  CHECK(fabsf(out.contrast_factor - stock->contrast_factor * 1.1f) < 1e-6f);
  CHECK(fabsf(out.bands[3].chroma_factor -
              stock->bands[3].chroma_factor * 1.2f) < 1e-6f);
  CHECK(fabsf(out.bands[3].hue_turn_degrees -
              (stock->bands[3].hue_turn_degrees + 3)) < 1e-5f);
  CHECK(out.paper_black_density == 2.3f);
  CHECK(fabsf(out.cast_shift[0] - (stock->cast_shift[0] + 0.01f)) < 1e-6f);
  CHECK(out.highlight_tint.oklab_chroma_amount < 1e-6f);
}

static void test_an_emulsion_without_a_paper_prints_on_its_own(void) {
  const ft_emulsion* gold = ft_find_emulsion("kodak-gold-200");
  ft_emulsion printed;
  ft_finish_parameters finish;
  CHECK(ft_get_paper_emulsion(gold, NULL, &printed, &finish, &error) == 0);
  CHECK(memcmp(&printed, gold, sizeof printed) == 0);
  CHECK(ft_get_paper_emulsion(gold, ft_find_paper("kodak-royal"), &printed,
                              &finish, &error) == 0);
  CHECK(printed.print_parameters == &finish);
  CHECK(printed.paper && strcmp(printed.paper, "kodak-royal") == 0);
  CHECK(strcmp(printed.id, gold->id) == 0);
  CHECK(ft_get_paper_emulsion(gold, ft_find_paper("fuji-type-r"), &printed,
                              &finish, &error) == -1);
}

static void test_the_guard_leaves_a_finish_inside_the_limits_alone(void) {
  ft_finish_parameters guarded;
  ft_guard_finish(&ft_finish_neutral, FT_RENDER_NEGATIVE, &guarded);
  CHECK(memcmp(&guarded, &ft_finish_neutral, sizeof guarded) == 0);
}

static ft_finish_parameters make_wild_finish(void) {
  ft_finish_parameters wild = ft_finish_neutral;
  for(uint32_t band = 0; band < FT_FINISH_BANDS; band++) {
    wild.bands[band].chroma_factor = 2.5f;
    wild.bands[band].hue_turn_degrees = 25;
  }
  return wild;
}

static void test_the_guard_brings_a_wild_finish_inside_and_keeps_most_of_it(
  void) {
  ft_finish_parameters guarded;
  ft_finish_parameters wild = make_wild_finish();
  CHECK(is_inside(measure(&wild)) == false);
  ft_guard_finish(&wild, FT_RENDER_NEGATIVE, &guarded);
  CHECK(is_inside(measure(&guarded)));
  CHECK(measure(&guarded).highest_chroma_ratio >
        FT_FINISH_MAX_CHROMA_RATIO - 0.1);
}

static void test_the_guard_leaves_a_bw_finish_alone(void) {
  ft_finish_parameters guarded;
  ft_finish_parameters wild = make_wild_finish();
  ft_guard_finish(&wild, FT_RENDER_BW, &guarded);
  CHECK(memcmp(&guarded, &wild, sizeof guarded) == 0);
}

static void test_every_stock_on_every_paper_prints_inside_the_limits(void) {
  const ft_emulsion* emulsion;
  const ft_paper* paper;
  ft_emulsion printed;
  ft_finish_parameters finish;
  ft_finish_parameters guarded;
  uint32_t pairs = 0;
  for(uint32_t i = 0; (emulsion = ft_get_emulsion_at(i)) != NULL; i++) {
    if(emulsion->print != &ft_print_module_finish) continue;
    for(int32_t j = -1;; j++) {
      paper = j < 0 ? NULL : ft_get_paper_at((uint32_t)j);
      if(j >= 0 && paper == NULL) break;
      if(paper != NULL && ft_check_paper(paper, emulsion, &error) != 0) {
        continue;
      }
      CHECK(ft_get_paper_emulsion(emulsion, paper, &printed, &finish, &error) ==
            0);
      ft_guard_finish(printed.print_parameters, emulsion->mode, &guarded);
      if(emulsion->mode != FT_RENDER_BW) {
        worst_on_a_finer_ring w = measure(&guarded);
        if(is_inside(w) == false) {
          fprintf(stderr, "%s on %s: chroma %.2f..%.2f turn %.1f skin %.1f\n",
                  emulsion->id, paper ? paper->id : "-", w.lowest_chroma_ratio,
                  w.highest_chroma_ratio, w.largest_turn_degrees,
                  w.largest_skin_turn_degrees);
        }
        CHECK(is_inside(w));
      }
      pairs++;
    }
  }
  CHECK(pairs == 10 + 7 * 6 + 2 * 3 + 6);
}

int main(void) {
  test_paper_ids_are_unique_and_fit_a_print_file();
  test_a_paper_prints_only_its_film_types();
  test_generic_emulsions_print_on_their_own_only();
  test_a_change_multiplies_factors_adds_shifts_and_cancels_opposite_tints();
  test_an_emulsion_without_a_paper_prints_on_its_own();
  test_the_guard_leaves_a_finish_inside_the_limits_alone();
  test_the_guard_brings_a_wild_finish_inside_and_keeps_most_of_it();
  test_the_guard_leaves_a_bw_finish_alone();
  test_every_stock_on_every_paper_prints_inside_the_limits();
  return TEST_DONE();
}
