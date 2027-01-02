/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ft_emulsion.h"
#include "ft_paper.h"
#include "ft_pm.h"
#include "ft_print.h"
#include "ft_stats.h"
#include "test/ftest.h"

#define RAMP_STEPS 2000
#define TONES_IN_TICKET 10
#define AUTO_EXPOSURE_THE_TICKET_MEASURED_WITH 0.34f
#define CUBE_ROUNDING_SRGB_LEVELS 0.05

typedef struct look {
  ft_emulsion emulsion;
  ft_finish_parameters finish;
  ft_recipe recipe;
} look;

typedef struct ramp {
  float linear[RAMP_STEPS + 1][3];
} ramp;

static ft_print_render* print;
static ft_err error;
static ramp before;
static ramp after;

static const ft_tone NO_TONE = {0, 0, 0, 0};
static const float ORANGE_MASK[3] = {0.25f, 0.6f, 0.9f};
static const float SLIDE_BLACK[3] = {3.0f, 3.0f, 3.0f};

static void load_look(const char* emulsion_id, const char* paper_id_or_empty,
                      float exposure_stops, look* into) {
  const ft_emulsion* stock = ft_find_emulsion(emulsion_id);
  CHECK(stock != NULL);
  CHECK(ft_get_paper_emulsion(stock,
                              paper_id_or_empty[0] != '\0'
                                ? ft_find_paper(paper_id_or_empty)
                                : NULL,
                              &into->emulsion, &into->finish, &error) == 0);
  ft_init_recipe(&into->recipe, stock->mode);
  memcpy(into->recipe.base_or_slide_black_density,
         stock->mode == FT_RENDER_SLIDE ? SLIDE_BLACK : ORANGE_MASK,
         sizeof into->recipe.base_or_slide_black_density);
  if(stock->mode != FT_RENDER_SLIDE) {
    const ft_stock_film_parameters* film = stock->film_parameters;
    for(uint32_t channel = 0; channel < 3; channel++) {
      into->recipe.highlight_above_base_density[channel] =
        film->green_range_density;
    }
  }
  into->recipe.print_exposure_stops = exposure_stops;
  into->emulsion.print->set_recipe_paper(into->emulsion.print_parameters,
                                         &into->recipe);
}

static double ranges_the_ramp_spans = 1;

static void get_transmittance(const look* of, uint32_t step, float out[3]) {
  double part = (double)step / RAMP_STEPS;
  if(of->recipe.mode != FT_RENDER_SLIDE) part *= ranges_the_ramp_spans;
  for(uint32_t channel = 0; channel < 3; channel++) {
    uint32_t from = of->recipe.mode == FT_RENDER_BW ? 1 : channel;
    double base = of->recipe.base_or_slide_black_density[from];
    double density =
      of->recipe.mode == FT_RENDER_SLIDE
        ? base * (1 - part)
        : base + part * of->recipe.highlight_above_base_density[from];
    out[channel] = (float)pow(10, -density);
  }
}

static void print_ramp(const look* of, ft_tone tone, ramp* into) {
  CHECK(ft_compile_print(&of->emulsion, &of->recipe, tone, print, &error) == 0);
  for(uint32_t step = 0; step <= RAMP_STEPS; step++) {
    float transmittance[3];
    get_transmittance(of, step, transmittance);
    ft_apply_print(print, transmittance, into->linear[step], 1);
  }
}

static double get_level(const float linear[3]) {
  return 255 * ft_encode_srgb(linear[1]);
}

static double get_level_where_it_was(double level_before) {
  uint32_t step = 0;
  while(step < RAMP_STEPS && get_level(before.linear[step]) < level_before) {
    step++;
  }
  return get_level(after.linear[step]);
}

static void test_each_slider_at_100_gives_the_levels_in_the_ticket(void) {
  static const double BEFORE[TONES_IN_TICKET] = {22,  35,  49,  75,  98,
                                                 128, 160, 188, 210, 226};
  static const struct {
    ft_tone tone;
    double levels[TONES_IN_TICKET];
  } ROWS[] = {
    {{100, 0, 0, 0}, {43, 51, 61, 81, 101, 129, 160, 188, 210, 226}},
    {{0, 100, 0, 0}, {22, 44, 63, 89, 109, 133, 161, 188, 210, 226}},
    {{0, 0, 100, 0}, {22, 35, 49, 76, 100, 134, 172, 203, 220, 226}},
    {{0, 0, 0, 100}, {22, 35, 49, 75, 98, 129, 164, 196, 224, 245}},
  };
  look grade_2;
  load_look("kodak-t-max-100", "ilford-fb-grade-2",
            AUTO_EXPOSURE_THE_TICKET_MEASURED_WITH, &grade_2);
  print_ramp(&grade_2, NO_TONE, &before);
  CHECK_NEAR(get_level(before.linear[0]), 22, 1);
  CHECK_NEAR(get_level(before.linear[RAMP_STEPS]), 226, 1);
  for(uint32_t row = 0; row < sizeof ROWS / sizeof ROWS[0]; row++) {
    print_ramp(&grade_2, ROWS[row].tone, &after);
    for(uint32_t tone = 0; tone < TONES_IN_TICKET; tone++) {
      CHECK_NEAR(get_level_where_it_was(BEFORE[tone]), ROWS[row].levels[tone],
                 1.6);
    }
  }
}

static void test_a_dense_negative_printed_darker_moves_the_same_levels(void) {
  static const struct {
    ft_tone tone;
    double level_before;
    double level_after;
  } BY_THE_FORMULA_FROM_BLACK_16_TO_WHITE_226[] = {
    {{0, 0, -100, 0}, 205, 192.6}, {{0, 0, -100, 0}, 188, 172.6},
    {{0, 100, 0, 0}, 38, 50.8},    {{0, 100, 0, 0}, 205, 205},
    {{0, 0, 0, -100}, 205, 192.5}, {{0, 0, 0, -100}, 104, 103.4},
  };
  look grade_2;
  load_look("kodak-t-max-100", "ilford-fb-grade-2", -2, &grade_2);
  ranges_the_ramp_spans = 2;
  print_ramp(&grade_2, NO_TONE, &before);
  for(uint32_t row = 0;
      row < sizeof BY_THE_FORMULA_FROM_BLACK_16_TO_WHITE_226 /
              sizeof BY_THE_FORMULA_FROM_BLACK_16_TO_WHITE_226[0];
      row++) {
    print_ramp(&grade_2, BY_THE_FORMULA_FROM_BLACK_16_TO_WHITE_226[row].tone,
               &after);
    CHECK_NEAR(get_level_where_it_was(
                 BY_THE_FORMULA_FROM_BLACK_16_TO_WHITE_226[row].level_before),
               BY_THE_FORMULA_FROM_BLACK_16_TO_WHITE_226[row].level_after, 1);
  }
  ranges_the_ramp_spans = 1;
}

static double get_luminance(const float linear[3]) {
  return 0.2627 * linear[0] + 0.6780 * linear[1] + 0.0593 * linear[2];
}

static void check_no_tone_turns_around(const look* of, ft_tone tone) {
  print_ramp(of, tone, &after);
  for(uint32_t step = 1; step <= RAMP_STEPS; step++) {
    double darker = 255 * ft_encode_srgb(get_luminance(after.linear[step - 1]));
    double brighter = 255 * ft_encode_srgb(get_luminance(after.linear[step]));
    CHECK(brighter >= darker - CUBE_ROUNDING_SRGB_LEVELS);
  }
}

static uint32_t count_sliders_up(uint32_t corner) {
  return (corner & 1) + (corner >> 1 & 1) + (corner >> 2 & 1) + (corner >> 3);
}

static void test_no_slider_position_turns_tones_around(void) {
  static const struct {
    const char* emulsion;
    const char* paper_or_empty;
  } LOOKS[] = {
    {"kodak-t-max-100", "ilford-fb-grade-2"},
    {"kodak-t-max-100", ""},
    {"kodak-t-max-100", "ilford-fb-selenium"},
    {"generic-bw", ""},
    {"generic-neg", ""},
    {"kodak-portra-400", ""},
    {"generic-slide", ""},
    {"fujichrome-velvia-100", ""},
  };
  static const float EXPOSURE_STOPS[] = {-6, -2, 0, 2, 6};
  for(uint32_t at = 0; at < sizeof LOOKS / sizeof LOOKS[0]; at++) {
    for(uint32_t stop = 0; stop < 5; stop++) {
      look one;
      load_look(LOOKS[at].emulsion, LOOKS[at].paper_or_empty,
                EXPOSURE_STOPS[stop], &one);
      for(uint32_t corner = 0; corner < 16; corner++) {
        bool is_in_the_half_with_every_three_sliders =
          count_sliders_up(corner) % 2 == stop % 2;
        if(is_in_the_half_with_every_three_sliders == false) continue;
        ft_tone tone = {
          (corner & 1) != 0 ? 100 : -100, (corner & 2) != 0 ? 100 : -100,
          (corner & 4) != 0 ? 100 : -100, (corner & 8) != 0 ? 100 : -100};
        check_no_tone_turns_around(&one, tone);
      }
    }
  }
}

static void test_all_at_0_prints_exactly_the_film_and_paper(void) {
  static const char* const EMULSIONS[] = {"kodak-t-max-100", "generic-bw",
                                          "generic-neg", "kodak-portra-400",
                                          "generic-slide"};
  static ft_print_tables untouched;
  ft_print_render* reference = ft_new_print_render();
  CHECK(reference != NULL);
  for(uint32_t at = 0; at < sizeof EMULSIONS / sizeof EMULSIONS[0]; at++) {
    look one;
    load_look(EMULSIONS[at], "", 0.5f, &one);
    CHECK(ft_compile_print(&one.emulsion, &one.recipe,
                           (ft_tone){100, 100, 100, 100}, print, &error) == 0);
    if(one.emulsion.print->compile != NULL) {
      CHECK(one.emulsion.print->compile(one.emulsion.print_parameters,
                                        &one.recipe, reference, &error) == 0);
      ft_borrow_print_tables(reference, &untouched);
    }
    print_ramp(&one, NO_TONE, &after);
    for(uint32_t step = 0; step <= RAMP_STEPS; step += 10) {
      float transmittance[3];
      float expected[3];
      get_transmittance(&one, step, transmittance);
      if(one.emulsion.print->compile != NULL) {
        ft_apply_print(reference, transmittance, expected, 1);
        CHECK(memcmp(expected, after.linear[step], sizeof expected) == 0);
      } else {
        ft_render_pixel_directly(&one.recipe, transmittance, expected);
        for(uint32_t channel = 0; channel < 3; channel++) {
          CHECK_NEAR(after.linear[step][channel], expected[channel], 2e-5);
        }
      }
    }
  }
  ft_free_print_render(reference);
}

static void test_shadows_and_highlights_leave_the_ends_where_they_are(void) {
  look grade_2;
  load_look("kodak-t-max-100", "ilford-fb-grade-2",
            AUTO_EXPOSURE_THE_TICKET_MEASURED_WITH, &grade_2);
  print_ramp(&grade_2, NO_TONE, &before);
  for(int32_t sign = -1; sign <= 1; sign += 2) {
    print_ramp(&grade_2, (ft_tone){0, 100 * sign, 100 * sign, 0}, &after);
    CHECK_NEAR(get_level(after.linear[0]), get_level(before.linear[0]), 0.01);
    CHECK_NEAR(get_level(after.linear[RAMP_STEPS]),
               get_level(before.linear[RAMP_STEPS]), 0.01);
  }
}

static double get_red_to_blue(const float linear[3]) {
  return linear[0] / linear[2];
}

static void test_colour_gets_lighter_and_keeps_its_hue(void) {
  static const char* const EMULSIONS[] = {"generic-neg", "kodak-portra-400",
                                          "generic-slide"};
  for(uint32_t at = 0; at < sizeof EMULSIONS / sizeof EMULSIONS[0]; at++) {
    look one;
    load_look(EMULSIONS[at], "", 0, &one);
    float grey[3];
    float warm[3];
    float plain[3];
    float lifted[3];
    get_transmittance(&one, RAMP_STEPS * 2 / 5, grey);
    memcpy(warm, grey, sizeof warm);
    warm[0] *= at == 2 ? 1.5f : 0.7f;
    CHECK(ft_compile_print(&one.emulsion, &one.recipe, NO_TONE, print,
                           &error) == 0);
    ft_apply_print(print, warm, plain, 1);
    CHECK(ft_compile_print(&one.emulsion, &one.recipe, (ft_tone){0, 100, 0, 0},
                           print, &error) == 0);
    ft_apply_print(print, warm, lifted, 1);
    CHECK(get_luminance(lifted) > get_luminance(plain) * 1.02);
    CHECK_NEAR(get_red_to_blue(lifted) / get_red_to_blue(plain), 1, 0.02);
  }
}

static void test_a_film_without_a_finish_reaches_the_gpu_tables(void) {
  look negative;
  look grey;
  ft_print_tables tables;
  load_look("generic-neg", "", 0, &negative);
  CHECK(ft_compile_print(&negative.emulsion, &negative.recipe, NO_TONE, print,
                         &error) == 0);
  ft_borrow_print_tables(print, &tables);
  CHECK(tables.has_colour_stage == 0);
  CHECK(ft_compile_print(&negative.emulsion, &negative.recipe,
                         (ft_tone){0, 0, 0, 1}, print, &error) == 0);
  ft_borrow_print_tables(print, &tables);
  CHECK(tables.has_colour_stage == 1);
  CHECK(tables.cube_nodes_or_null_without_colour_stage != NULL);
  load_look("generic-bw", "", 0, &grey);
  CHECK(ft_compile_print(&grey.emulsion, &grey.recipe, (ft_tone){0, 0, 0, 1},
                         print, &error) == 0);
  ft_borrow_print_tables(print, &tables);
  CHECK(tables.has_colour_stage == 0);
}

static void test_a_value_past_100_is_refused(void) {
  look one;
  load_look("generic-bw", "", 0, &one);
  CHECK(ft_compile_print(&one.emulsion, &one.recipe, (ft_tone){0, 0, -101, 0},
                         print, &error) != 0);
  CHECK(strcmp(error.message,
               "tone: highlights -101 is out of range (-100..100)") == 0);
}

int main(void) {
  print = ft_new_print_render();
  CHECK(print != NULL);
  test_each_slider_at_100_gives_the_levels_in_the_ticket();
  test_a_dense_negative_printed_darker_moves_the_same_levels();
  ranges_the_ramp_spans = 2;
  test_no_slider_position_turns_tones_around();
  ranges_the_ramp_spans = 1;
  test_all_at_0_prints_exactly_the_film_and_paper();
  test_shadows_and_highlights_leave_the_ends_where_they_are();
  test_colour_gets_lighter_and_keeps_its_hue();
  test_a_film_without_a_finish_reaches_the_gpu_tables();
  test_a_value_past_100_is_refused();
  ft_free_print_render(print);
  return TEST_DONE();
}
